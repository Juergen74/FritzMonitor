#pragma once

#include <string>
#include <atomic>

#include "FritzBox.h"

enum class ReceiveStatus
{
    Message,
    Timeout,
    Error
};

struct ReceiveResult
{
    ReceiveStatus status;
    std::string message;
    std::string senderIp;
    int senderPort = 0;
};

class FritzBoxConnection
{
public:
    explicit FritzBoxConnection(const FritzBox& box);
    FritzBoxConnection(std::string host, std::string ip, int sipPort, int localPort);

    ~FritzBoxConnection();

    bool open();
    void close();

    bool send(
        const std::string& message,
        const std::string& destinationIp,
        int destinationPort);

    ReceiveResult receive(const std::atomic<bool>* running = nullptr);

    const std::string& getHost() const;
    const std::string& getFritzBoxIp() const;
    const std::string& getLocalIp() const;

    int getSipPort() const;
    int getLocalPort() const;

private:
    bool determineLocalIp();

    std::string host;
    std::string fritzBoxIp;
    std::string localIp;
    int sipPort = 5060;
    int localPort = 5062;

    int socketFd = -1;
};
