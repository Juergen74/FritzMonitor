#pragma once

#include <string>

class FritzBox
{
public:
    FritzBox();

    // A box at a known address, without looking up fritz.box.
    FritzBox(std::string host, std::string ip);

    bool isDetected() const;
    bool refreshDetection();

    // Whether ip is on the local network, as every FRITZ!Box is.
    static bool isLocalAddress(const std::string& ip);

    const std::string& getHost() const;
    const std::string& getIp() const;
    const std::string& getSipUsername() const;
    const std::string& getSipPhoneName() const;

private:
    bool detect();

    std::string host;
    std::string ip;
    std::string sipUsername;
    std::string sipPhoneName;
    bool detected = false;
};
