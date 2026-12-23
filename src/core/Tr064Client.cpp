#include "Tr064Client.h"
#include "Localization.h"
#include "Utils.h"
#include "pugixml.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <iostream>
#include <random>
#include <sstream>
#include <thread>
#include <utility>

#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace
{
    constexpr char AUTH_CONTROL_URL[] = "/upnp/control/x_auth";
    constexpr char AUTH_SERVICE_TYPE[] = "urn:dslforum-org:service:X_AVM-DE_Auth:1";
    constexpr std::size_t MAX_RESPONSE_SIZE = 1024 * 1024;

    std::string_view httpBody(std::string_view raw)
    {
        const auto start = raw.find("\r\n\r\n");
        return start == std::string_view::npos ? std::string_view{} : raw.substr(start + 4);
    }

    std::string lowercase(std::string_view text)
    {
        std::string result(text);
        std::transform(result.begin(), result.end(), result.begin(),
            [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
        return result;
    }

    // Value of an HTTP header (name in lower case), or empty.
    std::string headerValue(std::string_view raw, std::string_view name)
    {
        const auto headerEnd = raw.find("\r\n\r\n");
        const std::string headers = lowercase(raw.substr(0, headerEnd));
        const std::string needle = "\r\n" + std::string(name) + ":";
        const auto start = headers.find(needle);
        if (start == std::string::npos)
            return {};
        auto valueStart = start + needle.size();
        auto valueEnd = headers.find("\r\n", valueStart);
        if (valueEnd == std::string::npos)
            valueEnd = headers.size();
        while (valueStart < valueEnd && (raw[valueStart] == ' ' || raw[valueStart] == '\t'))
            ++valueStart;
        return std::string(raw.substr(valueStart, valueEnd - valueStart));
    }

    // A quoted or plain parameter of a Digest challenge, such as realm="x".
    std::string challengeValue(std::string_view challenge, std::string_view key)
    {
        const std::string lower = lowercase(challenge);
        std::size_t position = 0;
        while ((position = lower.find(key, position)) != std::string::npos)
        {
            const bool startsWord = position == 0 ||
                lower[position - 1] == ' ' || lower[position - 1] == ',';
            auto after = position + key.size();
            while (after < lower.size() && lower[after] == ' ')
                ++after;
            if (!startsWord || after >= lower.size() || lower[after] != '=')
            {
                position += key.size();
                continue;
            }
            ++after;
            while (after < lower.size() && lower[after] == ' ')
                ++after;
            if (after < challenge.size() && challenge[after] == '"')
            {
                const auto end = challenge.find('"', after + 1);
                if (end == std::string_view::npos)
                    return {};
                return std::string(challenge.substr(after + 1, end - after - 1));
            }
            const auto end = challenge.find(',', after);
            auto value = challenge.substr(after, end == std::string_view::npos ? std::string_view::npos : end - after);
            while (!value.empty() && value.back() == ' ')
                value.remove_suffix(1);
            return std::string(value);
        }
        return {};
    }

    pugi::xml_node findElement(const pugi::xml_document& document, std::string_view name)
    {
        return document.find_node([name](pugi::xml_node node) {
            if (node.type() != pugi::node_element)
                return false;
            std::string_view element = node.name();
            const auto colon = element.find(':');
            if (colon != std::string_view::npos)
                element.remove_prefix(colon + 1);
            return element == name;
        });
    }
}

// ============================================================
// Tr064Response
// ============================================================

std::string Tr064Response::value(std::string_view name) const
{
    const auto body = httpBody(raw);
    pugi::xml_document document;
    if (body.empty() || !document.load_buffer(body.data(), body.size()))
        return {};
    return findElement(document, name).text().as_string();
}

bool Tr064Response::has(std::string_view name) const
{
    const auto body = httpBody(raw);
    pugi::xml_document document;
    if (body.empty() || !document.load_buffer(body.data(), body.size()))
        return false;
    return static_cast<bool>(findElement(document, name));
}

Tr064Response Tr064Client::parse(const std::string& raw)
{
    Tr064Response response;
    response.raw = raw;

    // Status line: "HTTP/1.1 200 OK".
    if (!raw.starts_with("HTTP/"))
        return response;
    const auto space = raw.find(' ');
    if (space == std::string::npos || space + 4 > raw.size())
        return response;
    int status = 0;
    const auto parsed = std::from_chars(raw.data() + space + 1, raw.data() + space + 4, status);
    if (parsed.ec != std::errc{})
        return response;
    response.httpStatus = status;

    const auto body = httpBody(raw);
    pugi::xml_document document;
    if (!body.empty() && document.load_buffer(body.data(), body.size()))
    {
        const auto code = findElement(document, "errorCode");
        if (code)
        {
            response.errorCode = code.text().as_int();
            response.errorDescription = findElement(document, "errorDescription").text().as_string();
        }
    }
    return response;
}

std::string Tr064Client::xmlEscape(std::string_view text)
{
    std::string escaped;
    escaped.reserve(text.size());
    for (char ch : text)
    {
        switch (ch)
        {
            case '&': escaped += "&amp;"; break;
            case '<': escaped += "&lt;"; break;
            case '>': escaped += "&gt;"; break;
            case '"': escaped += "&quot;"; break;
            case '\'': escaped += "&apos;"; break;
            default: escaped += ch; break;
        }
    }
    return escaped;
}

// ============================================================
// Tr064Client
// ============================================================

Tr064Client::Tr064Client(std::string ip, std::string host, unsigned short port,
                         std::chrono::milliseconds timeout)
    : ip(std::move(ip)), host(std::move(host)), port(port), timeout(timeout)
{
}

void Tr064Client::setCredentials(std::string username, std::string password)
{
    this->username = std::move(username);
    this->password = std::move(password);
}

void Tr064Client::clearCredentials()
{
    username.clear();
    password.clear();
}

void Tr064Client::setSecondFactorPollInterval(std::chrono::milliseconds interval)
{
    pollInterval = interval;
}

// Connects, sends one HTTP request and reads until the box closes the
// connection. The whole exchange is bounded by the timeout.
std::string Tr064Client::send(const std::string& httpRequest) const
{
    using Clock = std::chrono::steady_clock;
    const auto deadline = Clock::now() + timeout;

    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* result = nullptr;
    if (ip.empty() || getaddrinfo(ip.c_str(), std::to_string(port).c_str(), &hints, &result) != 0)
        return {};

    const int sock = socket(result->ai_family, result->ai_socktype, result->ai_protocol);
    if (sock < 0)
    {
        freeaddrinfo(result);
        return {};
    }
    struct SocketGuard
    {
        int fd;
        ~SocketGuard() { close(fd); }
    } guard{sock};

#ifdef SO_NOSIGPIPE
    const int noSigpipe = 1;
    setsockopt(sock, SOL_SOCKET, SO_NOSIGPIPE, &noSigpipe, sizeof(noSigpipe));
#endif
    const int flags = fcntl(sock, F_GETFL);
    if (flags < 0 || fcntl(sock, F_SETFL, flags | O_NONBLOCK) < 0)
    {
        freeaddrinfo(result);
        return {};
    }

    const auto waitFor = [&](short events) {
        while (true)
        {
            const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - Clock::now()).count();
            if (remaining <= 0)
                return false;
            pollfd descriptor{sock, events, 0};
            const int ready = poll(&descriptor, 1, static_cast<int>(remaining));
            if (ready > 0)
                return true;
            if (ready < 0 && errno != EINTR)
                return false;
        }
    };

    const int connected = connect(sock, result->ai_addr, result->ai_addrlen);
    freeaddrinfo(result);
    if (connected < 0)
    {
        if (errno != EINPROGRESS || !waitFor(POLLOUT))
            return {};
        int error = 0;
        socklen_t errorSize = sizeof(error);
        if (getsockopt(sock, SOL_SOCKET, SO_ERROR, &error, &errorSize) < 0 || error != 0)
            return {};
    }

#ifdef MSG_NOSIGNAL
    constexpr int sendFlags = MSG_NOSIGNAL;
#else
    constexpr int sendFlags = 0;
#endif
    std::size_t sent = 0;
    while (sent < httpRequest.size())
    {
        if (!waitFor(POLLOUT))
            return {};
        const ssize_t count = ::send(sock, httpRequest.data() + sent, httpRequest.size() - sent, sendFlags);
        if (count < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
            continue;
        if (count <= 0)
            return {};
        sent += static_cast<std::size_t>(count);
    }

    std::string response;
    char buffer[4096];
    while (true)
    {
        if (!waitFor(POLLIN))
            return {};
        const ssize_t count = recv(sock, buffer, sizeof(buffer), 0);
        if (count < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
            continue;
        if (count < 0)
            return {};
        if (count == 0)
            break;
        response.append(buffer, static_cast<std::size_t>(count));
        if (response.size() > MAX_RESPONSE_SIZE)
            return {};
    }
    return response;
}

std::string Tr064Client::request(
    const std::string& controlUrl,
    const std::string& serviceType,
    const std::string& action,
    const std::string& arguments,
    const std::string& token)
{
    if (ip.empty() || password.empty())
    {
        std::cerr << "TR-064 request without FRITZ!Box address or login.\n";
        return {};
    }

    // Optional FRITZ!Box second-factor authorization token.
    std::string soapHeader;
    if (!token.empty())
    {
        soapHeader =
            "<s:Header>"
            "<avm:token xmlns:avm=\"avm.de\" s:mustUnderstand=\"1\">" +
            xmlEscape(token) +
            "</avm:token>"
            "</s:Header>";
    }

    const std::string body =
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
        "<s:Envelope "
        "xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
        "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\">" +
        soapHeader +
        "<s:Body>"
        "<u:" + action + " xmlns:u=\"" + serviceType + "\">" +
        arguments +
        "</u:" + action + ">"
        "</s:Body>"
        "</s:Envelope>";

    const auto buildRequest = [&](const std::string& authorization) {
        return "POST " + controlUrl + " HTTP/1.1\r\n"
               "Host: " + host + ":" + std::to_string(port) + "\r\n"
               "Content-Type: text/xml; charset=\"utf-8\"\r\n"
               "SOAPAction: \"" + serviceType + "#" + action + "\"\r\n"
               "Content-Length: " + std::to_string(body.size()) + "\r\n" +
               authorization +
               "Connection: close\r\n"
               "\r\n" +
               body;
    };

    // First attempt without credentials: the box answers with a challenge.
    std::string response = send(buildRequest(""));
    if (parse(response).httpStatus != 401)
        return response;

    const std::string challenge = headerValue(response, "www-authenticate");
    if (!lowercase(challenge).starts_with("digest"))
    {
        std::cerr << "Unsupported HTTP authentication challenge.\n";
        return response;
    }
    const std::string realm = challengeValue(challenge, "realm");
    const std::string nonce = challengeValue(challenge, "nonce");
    const std::string qop = challengeValue(challenge, "qop");
    if (realm.empty() || nonce.empty() || qop.find("auth") == std::string::npos)
    {
        std::cerr << "Unsupported HTTP Digest challenge.\n";
        return response;
    }

    std::random_device random;
    std::ostringstream cnonceStream;
    cnonceStream << std::hex << random() << random();
    const std::string cnonce = cnonceStream.str();
    const std::string nonceCount = "00000001";

    const std::string ha1 = Utils::md5(username + ":" + realm + ":" + password);
    const std::string ha2 = Utils::md5("POST:" + controlUrl);
    if (ha1.empty() || ha2.empty())
    {
        std::cerr << "Could not compute the HTTP Digest credentials.\n";
        return {};
    }
    const std::string digestResponse = Utils::md5(
        ha1 + ":" + nonce + ":" + nonceCount + ":" + cnonce + ":auth:" + ha2);
    if (digestResponse.empty())
    {
        std::cerr << "Could not compute the HTTP Digest response.\n";
        return {};
    }

    const std::string authorization =
        "Authorization: Digest "
        "username=\"" + username + "\", "
        "realm=\"" + realm + "\", "
        "nonce=\"" + nonce + "\", "
        "uri=\"" + controlUrl + "\", "
        "algorithm=MD5, "
        "response=\"" + digestResponse + "\", "
        "qop=auth, "
        "nc=" + nonceCount + ", "
        "cnonce=\"" + cnonce + "\"\r\n";

    return send(buildRequest(authorization));
}

Tr064Response Tr064Client::call(
    const std::string& controlUrl,
    const std::string& serviceType,
    const std::string& action,
    const std::string& arguments,
    const std::string& token)
{
    return parse(request(controlUrl, serviceType, action, arguments, token));
}

// ============================================================
// FRITZ!Box second-factor authentication
// ============================================================

bool Tr064Client::authorizeSecondFactor(std::string& token, const StatusCallback& status)
{
    const auto report = [&](const std::string& message) {
        if (status)
            status(message);
    };

    token.clear();
    report(Localization::tr("Starting FRITZ!Box authorization..."));

    const std::string response = request(
        AUTH_CONTROL_URL, AUTH_SERVICE_TYPE, "SetConfig", "<NewAction>start</NewAction>");

    const auto body = httpBody(response);
    if (body.empty())
    {
        report(Localization::tr("Could not read authentication response."));
        std::cerr << "Could not read authentication response.\n";
        return false;
    }

    pugi::xml_document doc;
    if (!doc.load_buffer(body.data(), body.size()))
    {
        report(Localization::tr("Could not parse authentication response."));
        std::cerr << "Could not parse authentication response.\n";
        return false;
    }

    const auto tokenNode = findElement(doc, "NewToken");
    const auto methodsNode = findElement(doc, "NewMethods");
    if (!tokenNode || !methodsNode)
    {
        report(Localization::tr("The FRITZ!Box returned no authentication token."));
        std::cerr << "FRITZ!Box did not return an authentication token.\n";
        return false;
    }

    token = tokenNode.text().as_string();
    const std::string methods = methodsNode.text().as_string();
    if (token.empty())
    {
        report(Localization::tr("The authentication token is empty."));
        std::cerr << "The authentication token is empty.\n";
        return false;
    }

    std::cout << "\nSecond-factor authentication required.\n"
              << "Available methods: " << methods << '\n';

    const std::string dtmfPrefix = "dtmf;";
    const auto dtmfPos = methods.find(dtmfPrefix);
    if (dtmfPos != std::string::npos)
    {
        const auto codeStart = dtmfPos + dtmfPrefix.size();
        const auto codeEnd = methods.find(',', codeStart);
        const std::string dialCode = methods.substr(
            codeStart, codeEnd == std::string::npos ? std::string::npos : codeEnd - codeStart);

        report(Localization::format(
            Localization::tr("Please dial %1 from a telephone connected to your FRITZ!Box."),
            {dialCode}));
        std::cout << "Please dial " << dialCode
                  << " from a telephone connected to your FRITZ!Box.\n"
                  << "FritzMonitor will check authorization automatically.\n";
    }
    else if (methods.find("button") != std::string::npos)
    {
        report(Localization::tr("Please press a button on your FRITZ!Box to authorize."));
        std::cout << "Please press a button on your FRITZ!Box.\n"
                  << "FritzMonitor will check authorization automatically.\n";
    }
    else
    {
        report(Localization::tr("No supported second-factor method is available."));
        std::cerr << "No supported second-factor method available.\n";
        token.clear();
        return false;
    }

    // Keep the method-specific instructions visible while polling.
    constexpr int attempts = 60;
    for (int attempt = 0; attempt < attempts; ++attempt)
    {
        const auto state = call(AUTH_CONTROL_URL, AUTH_SERVICE_TYPE, "GetState", "", token)
                               .value("NewState");

        if (state == "authenticated")
        {
            report(Localization::tr("Authorization successful!"));
            std::cout << "Second-factor authentication succeeded!\n";
            return true;
        }

        if (state == "blocked" || state == "failure" || state == "stopped")
        {
            report(Localization::format(
                Localization::tr("Authorization failed: %1."),
                {Localization::tr(state.c_str())}));
            std::cerr << "Second-factor authentication failed: " << state << '\n';
            token.clear();
            return false;
        }

        if (attempt + 1 < attempts)
            std::this_thread::sleep_for(pollInterval);
    }

    report(Localization::tr("Authorization timed out. Please try again."));
    std::cerr << "Timed out waiting for router authorization.\n";
    token.clear();
    return false;
}
