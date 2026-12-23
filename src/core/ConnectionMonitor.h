#pragma once

#include "CallInfo.h"
#include "CredentialStore.h"
#include "SipClient.h"

#include <functional>
#include <optional>
#include <stop_token>
#include <string>

enum class MonitorState
{
    Checking,
    NotDetected,
    // This computer has no phone password yet; needs setup. Reported at once
    // without an address, then again with address and username when found.
    PasswordMissing,
    KeyringFailed,   // The phone password could not be read from the keyring.
    Registering,
    Registered,
    RegistrationRejected,
    ChallengeTimeoutRetry,
    ChallengeTimeoutSetup,
    NetworkError,
    ProtocolError
};

struct MonitorStatus
{
    MonitorState state;
    std::string ip;
    std::string username;
};

class ConnectionMonitorBackend
{
public:
    virtual ~ConnectionMonitorBackend() = default;
    virtual std::string detect() = 0;
    // The phone password for monitor(). Called before each attempt.
    virtual CredentialStore::Status loadPassword() = 0;
    virtual SipRegistrationResult monitor(
        const std::string& ip, std::stop_token stop,
        const std::function<void()>& registered,
        const std::function<void(const CallInfo&)>& call) = 0;
    virtual std::optional<std::string> defaultUsername(std::stop_token stop) = 0;
    virtual void wait(std::stop_token stop) = 0;
};

class SetupPrompt
{
public:
    bool update(MonitorState state);

private:
    bool shown = false;
};

class ConnectionMonitor
{
public:
    using StatusCallback = std::function<void(const MonitorStatus&)>;
    using CallCallback = std::function<void(const CallInfo&)>;

    // Reads the phone password from the keyring; see
    // CredentialStore::loadPhonePassword().
    using PasswordLoader = std::function<CredentialStore::PhonePassword(bool mayAsk)>;

    ConnectionMonitor(StatusCallback status, CallCallback call, PasswordLoader loadPassword = {});
    void run(std::stop_token stop);
    void run(std::stop_token stop, ConnectionMonitorBackend& backend);

private:
    StatusCallback status;
    CallCallback call;
    PasswordLoader loadPassword;
};
