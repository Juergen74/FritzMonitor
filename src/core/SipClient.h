#pragma once

#include "FritzBoxConnection.h"
#include "CallInfo.h"

#include <atomic>
#include <chrono>
#include <functional>
#include <string>

enum class SipRegistrationResult
{
    Success,
    NetworkError,
    Rejected,
    ChallengeTimeout,
    ProtocolError
};

class SipClient
{
public:
    explicit SipClient(FritzBoxConnection& connection);

    SipRegistrationResult registerUser(
        const std::string& username,
        const std::string& password);

    SipRegistrationResult run(
        const std::function<bool()>& continueMonitoring = {},
        std::chrono::milliseconds renewalDelay = std::chrono::seconds(240),
        std::chrono::milliseconds keepAliveInterval = std::chrono::seconds(20));
    void stop();

    void setIncomingCallCallback(
        std::function<void(const CallInfo&)> callback);

private:
    FritzBoxConnection& connection;

    std::string username;
    std::string password;

    std::string callId;
    std::string fromTag;
    std::string lastCallId; // Of the last reported incoming call.
    std::string digestRealm;
    std::string digestNonce;

    int cseq = 1;
    std::atomic<bool> running{true};

    std::function<void(const CallInfo&)> incomingCallCallback;

    SipRegistrationResult refreshRegistration();
    bool sendKeepAlive();

    std::string getHeader(
        const std::string& message,
        const std::string& name);

    std::string getDigestParameter(
        const std::string& header,
        const std::string& parameter);

    bool sendRegister(
        bool authenticated,
        const std::string& realm = {},
        const std::string& nonce = {});

    void handleMessage(const std::string& message);
    void handleInvite(const std::string& message);
    void handleCancel(const std::string& message);

    void sendResponse(
        const std::string& message,
        int statusCode,
        const std::string& reasonPhrase);

    CallInfo parseCallInfo(const std::string& message);

    ReceiveResult receiveRegisterResponse(int expectedCSeq);
};
