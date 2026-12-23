#include "FritzBoxConnection.h"

#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>
#include <sys/time.h>
#include <poll.h>

#include <cerrno>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <chrono>
#include <utility>

FritzBoxConnection::FritzBoxConnection(const FritzBox& box)
    : host(box.getHost()),
      fritzBoxIp(box.getIp())
{
}

FritzBoxConnection::FritzBoxConnection(std::string host, std::string ip,
                                     int sipPort, int localPort)
    : host(std::move(host)), fritzBoxIp(std::move(ip)),
      sipPort(sipPort), localPort(localPort)
{
}

FritzBoxConnection::~FritzBoxConnection()
{
    close();
}

bool FritzBoxConnection::open()
{
    if (socketFd >= 0)
        return true;

    if (fritzBoxIp.empty())
    {
        std::cerr << "Cannot open connection: FRITZ!Box IP is unknown.\n";
        return false;
    }

    // --------------------------------------------------------
    // Create UDP socket
    // --------------------------------------------------------

    socketFd = socket(
        AF_INET,
        SOCK_DGRAM,
        0);

    if (socketFd < 0)
    {
        perror("socket");
        return false;
    }

    // --------------------------------------------------------
    // Configure UDP receive timeout
    // --------------------------------------------------------

    timeval timeout{};
    timeout.tv_sec = 3;
    timeout.tv_usec = 0;

    if (setsockopt(
            socketFd,
            SOL_SOCKET,
            SO_RCVTIMEO,
            &timeout,
            sizeof(timeout)) < 0)
    {
        perror("setsockopt SO_RCVTIMEO");
        close();
        return false;
    }

    // --------------------------------------------------------
    // Bind local UDP port
    // --------------------------------------------------------

    sockaddr_in localAddress{};

    localAddress.sin_family = AF_INET;
    localAddress.sin_addr.s_addr = htonl(INADDR_ANY);
    localAddress.sin_port = htons(localPort);

    if (bind(
            socketFd,
            reinterpret_cast<sockaddr*>(&localAddress),
            sizeof(localAddress)) < 0)
    {
        perror("bind");
        close();
        return false;
    }

    socklen_t addressLength = sizeof(localAddress);
    if (getsockname(socketFd, reinterpret_cast<sockaddr*>(&localAddress),
                    &addressLength) < 0)
    {
        perror("getsockname");
        close();
        return false;
    }
    localPort = ntohs(localAddress.sin_port);
    // Determine local IP
    if (!determineLocalIp())
    {
        close();
        return false;
    }

    return true;
}

void FritzBoxConnection::close()
{
    if (socketFd >= 0)
    {
        ::close(socketFd);
        socketFd = -1;
    }
}

bool FritzBoxConnection::send(
    const std::string& message,
    const std::string& destinationIp,
    int destinationPort)
{
    sockaddr_in destination{};

    destination.sin_family = AF_INET;
    destination.sin_port = htons(destinationPort);

    if (inet_pton(
            AF_INET,
            destinationIp.c_str(),
            &destination.sin_addr) != 1)
    {
        std::cerr
            << "Invalid destination IP: "
            << destinationIp
            << "\n";

        return false;
    }

    const ssize_t sent = ::sendto(
        socketFd,
        message.data(),
        message.size(),
        0,
        reinterpret_cast<sockaddr*>(&destination),
        sizeof(destination));

    if (sent < 0)
    {
        perror("sendto");
        return false;
    }

    return sent == static_cast<ssize_t>(message.size());
}

ReceiveResult FritzBoxConnection::receive(const std::atomic<bool>* running)
{
    if (running)
    {
        const auto deadline = std::chrono::steady_clock::now() +
            std::chrono::seconds(3);
        while (*running)
        {
            const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now()).count();
            if (remaining <= 0)
                return { ReceiveStatus::Timeout, {} };
            pollfd descriptor{socketFd, POLLIN, 0};
            const int result = poll(&descriptor, 1, static_cast<int>(std::min<long long>(remaining, 200)));
            if (result > 0)
                break;
            if (result < 0 && errno != EINTR)
            {
                perror("poll");
                return { ReceiveStatus::Error, {} };
            }
        }
        if (!*running)
            return { ReceiveStatus::Timeout, {} };
    }

    char buffer[8192];

    sockaddr_in senderAddress{};
    socklen_t senderLength = sizeof(senderAddress);

    const ssize_t received = recvfrom(
        socketFd,
        buffer,
        sizeof(buffer) - 1,
        0,
        reinterpret_cast<sockaddr*>(&senderAddress),
        &senderLength);

    if (received < 0)
    {
        if (errno == EAGAIN || errno == EWOULDBLOCK)
            return { ReceiveStatus::Timeout, {} };

        perror("recvfrom");
        return { ReceiveStatus::Error, {} };
    }

    buffer[received] = '\0';

    char senderIp[INET_ADDRSTRLEN]{};
    if (inet_ntop(AF_INET, &senderAddress.sin_addr, senderIp,
                  sizeof(senderIp)) == nullptr)
    {
        perror("inet_ntop");
        return { ReceiveStatus::Error, {} };
    }

    return {
        ReceiveStatus::Message,
        std::string(buffer, received),
        senderIp,
        ntohs(senderAddress.sin_port)
    };
}

bool FritzBoxConnection::determineLocalIp()
{
    const int tempSocket =
        socket(AF_INET, SOCK_DGRAM, 0);

    if (tempSocket < 0)
    {
        perror("socket");
        return false;
    }

    sockaddr_in fritzBoxAddress{};
    fritzBoxAddress.sin_family = AF_INET;
    fritzBoxAddress.sin_port = htons(sipPort);

    if (inet_pton(
            AF_INET,
            fritzBoxIp.c_str(),
            &fritzBoxAddress.sin_addr) != 1)
    {
        std::cerr
            << "Invalid FRITZ!Box IP: "
            << fritzBoxIp
            << "\n";

        ::close(tempSocket);
        return false;
    }

    if (::connect(
            tempSocket,
            reinterpret_cast<sockaddr*>(&fritzBoxAddress),
            sizeof(fritzBoxAddress)) < 0)
    {
        perror("connect");
        ::close(tempSocket);
        return false;
    }

    sockaddr_in localAddress{};
    socklen_t localAddressLength =
        sizeof(localAddress);

    if (getsockname(
            tempSocket,
            reinterpret_cast<sockaddr*>(&localAddress),
            &localAddressLength) < 0)
    {
        perror("getsockname");
        ::close(tempSocket);
        return false;
    }

    char addressBuffer[INET_ADDRSTRLEN]{};

    inet_ntop(
        AF_INET,
        &localAddress.sin_addr,
        addressBuffer,
        sizeof(addressBuffer));

    localIp = addressBuffer;

    ::close(tempSocket);

    return true;
}

const std::string& FritzBoxConnection::getHost() const
{
    return host;
}

const std::string& FritzBoxConnection::getFritzBoxIp() const
{
    return fritzBoxIp;
}

const std::string& FritzBoxConnection::getLocalIp() const
{
    return localIp;
}

int FritzBoxConnection::getSipPort() const
{
    return sipPort;
}

int FritzBoxConnection::getLocalPort() const
{
    return localPort;
}
