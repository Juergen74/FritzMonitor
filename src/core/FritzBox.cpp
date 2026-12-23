#include "FritzBox.h"

#include <arpa/inet.h>
#include <netdb.h>

#include <cstdint>
#include <iostream>
#include <utility>

namespace
{
    // The one phone every FritzMonitor installation shares. Its password is
    // random per box; see FritzBoxSetup.
    constexpr char SIP_USERNAME[] = "fritzmonitorapp";
    constexpr char SIP_PHONE_NAME[] = "FritzMonitor";
}

FritzBox::FritzBox()
    : sipUsername(SIP_USERNAME),
      sipPhoneName(SIP_PHONE_NAME),
      detected(detect())
{
}

FritzBox::FritzBox(std::string host, std::string ip)
    : host(std::move(host)),
      ip(std::move(ip)),
      sipUsername(SIP_USERNAME),
      sipPhoneName(SIP_PHONE_NAME),
      detected(true)
{
}

bool FritzBox::isDetected() const
{
    return detected;
}

bool FritzBox::detect()
{
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;

    addrinfo* result = nullptr;

    const int status = getaddrinfo(
        "fritz.box",
        nullptr,
        &hints,
        &result);

    if (status != 0)
        return false;

    auto* address =
        reinterpret_cast<sockaddr_in*>(result->ai_addr);

    char addressBuffer[INET_ADDRSTRLEN]{};

    if (inet_ntop(
            AF_INET,
            &address->sin_addr,
            addressBuffer,
            sizeof(addressBuffer)) == nullptr)
    {
        freeaddrinfo(result);
        return false;
    }

    freeaddrinfo(result);

    // Away from home, "fritz.box" is a name on the internet. Never register
    // or log in there.
    if (!isLocalAddress(addressBuffer))
        return false;

    // Runs every few seconds: log only a new address.
    if (ip != addressBuffer)
        std::cout << "FRITZ!Box detected: " << addressBuffer << '\n';

    host = "fritz.box";
    ip = addressBuffer;

    return true;
}

bool FritzBox::isLocalAddress(const std::string& ip)
{
    in_addr address{};
    if (inet_pton(AF_INET, ip.c_str(), &address) != 1)
        return false;

    const std::uint32_t value = ntohl(address.s_addr);
    return (value >> 24) == 10 ||     // 10.0.0.0/8
           (value >> 20) == 0xAC1 ||  // 172.16.0.0/12
           (value >> 16) == 0xC0A8 || // 192.168.0.0/16
           (value >> 16) == 0xA9FE || // 169.254.0.0/16, the box's emergency address
           (value >> 24) == 127;      // This computer, for tests
}

bool FritzBox::refreshDetection()
{
    detected = detect();
    return detected;
}

const std::string& FritzBox::getHost() const
{
    return host;
}

const std::string& FritzBox::getIp() const
{
    return ip;
}

const std::string& FritzBox::getSipUsername() const
{
    return sipUsername;
}

const std::string& FritzBox::getSipPhoneName() const
{
    return sipPhoneName;
}
