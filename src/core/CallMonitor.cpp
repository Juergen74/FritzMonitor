#include "CallMonitor.h"

#include "PhoneNumber.h"

#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <utility>
#include <vector>

namespace
{
std::vector<std::string_view> splitFields(std::string_view line)
{
    std::vector<std::string_view> fields;
    while (true)
    {
        const auto separator = line.find(';');
        fields.push_back(line.substr(0, separator));
        if (separator == std::string_view::npos)
            break;
        line.remove_prefix(separator + 1);
    }
    return fields;
}

std::string_view field(const std::vector<std::string_view>& fields, std::size_t index)
{
    return index < fields.size() ? fields[index] : std::string_view{};
}

std::string digitsOnly(std::string_view number)
{
    std::string digits;
    for (const char c : number)
        if (c >= '0' && c <= '9')
            digits += c;
    return digits;
}
}

std::optional<CallMonitor::Event> CallMonitor::parseLine(std::string_view line)
{
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n'))
        line.remove_suffix(1);
    const auto fields = splitFields(line);
    if (fields.size() < 4)
        return std::nullopt;

    Event event;
    event.connectionId = std::string(fields[2]);
    const auto type = fields[1];
    if (type == "RING")
    {
        event.kind = Kind::Ring;
        event.number = std::string(field(fields, 3));
    }
    else if (type == "CALL")
    {
        // date;CALL;id;extension;own number;called number;line;
        event.kind = Kind::Call;
        event.number = std::string(field(fields, 5));
    }
    else if (type == "CONNECT")
    {
        // date;CONNECT;id;extension;number;
        event.kind = Kind::Connect;
        event.number = std::string(field(fields, 4));
    }
    else if (type == "DISCONNECT")
    {
        event.kind = Kind::Disconnect;
    }
    else
    {
        return std::nullopt;
    }
    if (event.connectionId.empty())
        return std::nullopt;
    return event;
}

CallMonitor::Tracker::Tracker(std::string dialedNumber)
    : dialed(digitsOnly(dialedNumber)), dialedKey(PhoneNumber::germanMatchKey(dialedNumber))
{
}

bool CallMonitor::Tracker::matches(std::string_view number) const
{
    const auto key = PhoneNumber::germanMatchKey(number);
    if (!key.empty() && key == dialedKey)
        return true;
    // The box may log a local number with or without the area code: accept
    // one number ending with the other, but not short fragments.
    const auto digits = digitsOnly(number);
    if (digits.empty() || dialed.empty())
        return false;
    if (digits == dialed)
        return true;
    const auto& longer = digits.size() > dialed.size() ? digits : dialed;
    const auto& shorter = digits.size() > dialed.size() ? dialed : digits;
    return shorter.size() >= 6 && longer.ends_with(shorter);
}

bool CallMonitor::Tracker::feed(const Event& event)
{
    if (current == CallState::Ended)
        return false;
    switch (event.kind)
    {
        case Kind::Call:
            if (connectionId.empty() && matches(event.number))
                connectionId = event.connectionId;
            return false;
        case Kind::Connect:
            if (!connectionId.empty() && event.connectionId == connectionId && current == CallState::Waiting)
            {
                current = CallState::Answered;
                return true;
            }
            return false;
        case Kind::Disconnect:
            if (!connectionId.empty() && event.connectionId == connectionId)
            {
                current = CallState::Ended;
                return true;
            }
            return false;
        case Kind::Ring:
            return false;
    }
    return false;
}

CallMonitor::CallMonitor(std::string ip, int port) : ip(std::move(ip)), port(port)
{
}

CallMonitor::~CallMonitor()
{
    disconnect();
}

void CallMonitor::disconnect()
{
    if (socketFd >= 0)
        close(socketFd);
    socketFd = -1;
}

bool CallMonitor::connect(std::chrono::milliseconds timeout)
{
    disconnect();
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* result = nullptr;
    if (ip.empty() || getaddrinfo(ip.c_str(), std::to_string(port).c_str(), &hints, &result) != 0)
        return false;

    const int sock = socket(result->ai_family, result->ai_socktype, result->ai_protocol);
    if (sock < 0)
    {
        freeaddrinfo(result);
        return false;
    }
#ifdef SO_NOSIGPIPE
    const int noSigpipe = 1;
    setsockopt(sock, SOL_SOCKET, SO_NOSIGPIPE, &noSigpipe, sizeof(noSigpipe));
#endif
    const int flags = fcntl(sock, F_GETFL);
    if (flags < 0 || fcntl(sock, F_SETFL, flags | O_NONBLOCK) < 0)
    {
        freeaddrinfo(result);
        close(sock);
        return false;
    }

    const int connected = ::connect(sock, result->ai_addr, result->ai_addrlen);
    freeaddrinfo(result);
    if (connected < 0)
    {
        if (errno != EINPROGRESS)
        {
            close(sock);
            return false;
        }
        pollfd descriptor{sock, POLLOUT, 0};
        int ready;
        do
            ready = poll(&descriptor, 1, static_cast<int>(timeout.count()));
        while (ready < 0 && errno == EINTR);
        int error = 0;
        socklen_t errorSize = sizeof(error);
        if (ready <= 0 || getsockopt(sock, SOL_SOCKET, SO_ERROR, &error, &errorSize) < 0 || error != 0)
        {
            close(sock);
            return false;
        }
    }
    socketFd = sock;
    return true;
}

void CallMonitor::watch(std::stop_token stop, std::string dialedNumber,
                        const std::function<void(CallState)>& onChange, std::chrono::milliseconds waitLimit)
{
    using Clock = std::chrono::steady_clock;
    const auto giveUp = Clock::now() + waitLimit;
    Tracker tracker(std::move(dialedNumber));
    std::string pending;
    char buffer[1024];

    while (socketFd >= 0 && !stop.stop_requested())
    {
        if (tracker.state() == CallState::Waiting && Clock::now() >= giveUp)
            break;

        // Short waits, so a stop request is seen quickly.
        pollfd descriptor{socketFd, POLLIN, 0};
        const int ready = poll(&descriptor, 1, 200);
        if (ready < 0 && errno == EINTR)
            continue;
        if (ready < 0)
            break;
        if (ready == 0)
            continue;

        const ssize_t count = recv(socketFd, buffer, sizeof(buffer), 0);
        if (count < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
            continue;
        if (count <= 0)
            break; // The box closed the connection.
        pending.append(buffer, static_cast<std::size_t>(count));
        if (pending.size() > 64 * 1024)
            pending.clear(); // Not the call monitor.

        for (auto end = pending.find('\n'); end != std::string::npos; end = pending.find('\n'))
        {
            const auto line = pending.substr(0, end);
            pending.erase(0, end + 1);
            const auto event = parseLine(line);
            if (event && tracker.feed(*event))
            {
                onChange(tracker.state());
                if (tracker.state() == CallState::Ended)
                {
                    disconnect();
                    return;
                }
            }
        }
    }
    disconnect();
}
