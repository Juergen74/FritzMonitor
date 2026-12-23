#include "ConnectionMonitor.h"

#include <iostream>
#include <stop_token>
#include <string>
#include <vector>

namespace
{
class FakeBackend : public ConnectionMonitorBackend
{
public:
    explicit FakeBackend(std::stop_source& stop) : stop(stop) {}

    std::string detect() override
    {
        if (detectionIndex >= detections.size())
        {
            stop.request_stop();
            return {};
        }
        return detections[detectionIndex++];
    }

    CredentialStore::Status loadPassword() override
    {
        return passwordIndex < passwords.size() ? passwords[passwordIndex++]
                                                : CredentialStore::Status::Ok;
    }

    SipRegistrationResult monitor(const std::string&, std::stop_token,
                                  const std::function<void()>& registered,
                                  const std::function<void(const CallInfo&)>&) override
    {
        if (resultIndex >= results.size())
        {
            stop.request_stop();
            return SipRegistrationResult::NetworkError;
        }
        if (resultIndex == registeredAt)
            registered();
        return results[resultIndex++];
    }

    std::optional<std::string> defaultUsername(std::stop_token) override
    {
        ++usernameQueries;
        if (cancelLookup)
            stop.request_stop();
        return username;
    }

    void wait(std::stop_token) override { ++waits; }

    std::stop_source& stop;
    std::vector<std::string> detections;
    std::vector<SipRegistrationResult> results;
    std::vector<CredentialStore::Status> passwords; // Ok once used up.
    std::size_t passwordIndex = 0;
    std::size_t detectionIndex = 0;
    std::size_t resultIndex = 0;
    std::size_t registeredAt = 2;
    int usernameQueries = 0;
    int waits = 0;
    std::optional<std::string> username = "test-user";
    bool cancelLookup = false;
};
}

int main()
{
    std::stop_source stop;
    FakeBackend backend(stop);
    const std::string ip = "192.0.2.1";
    backend.detections = {"", ip, ip, ip, ip, "", ip, ip, ip};
    backend.results = {SipRegistrationResult::ChallengeTimeout,
                       SipRegistrationResult::ProtocolError,
                       SipRegistrationResult::NetworkError,
                       SipRegistrationResult::Rejected,
                       SipRegistrationResult::Rejected,
                       SipRegistrationResult::Rejected};
    std::vector<MonitorState> states;
    SetupPrompt prompt;
    int prompts = 0;
    int rejections = 0;
    ConnectionMonitor monitor([&](const MonitorStatus& status) {
        if (status.state != MonitorState::Checking)
            states.push_back(status.state);
        if (prompt.update(status.state))
            ++prompts;
        if (status.state == MonitorState::RegistrationRejected && ++rejections == 2)
            stop.request_stop();
    }, [](const CallInfo&) {});
    monitor.run(stop.get_token(), backend);

    const std::vector<MonitorState> expected{
        MonitorState::NotDetected,
        MonitorState::Registering, MonitorState::ChallengeTimeoutRetry,
        MonitorState::Registering, MonitorState::ProtocolError,
        MonitorState::Registering, MonitorState::Registered, MonitorState::NetworkError,
        MonitorState::Registering, MonitorState::NetworkError,
        MonitorState::Registering, MonitorState::RegistrationRejected,
        MonitorState::Registering, MonitorState::RegistrationRejected
    };
    if (states != expected || prompts != 1 || backend.usernameQueries != 2 || backend.waits != 7)
    {
        std::cerr << "Unexpected monitoring, retry, or setup-prompt behavior\n";
        return 1;
    }

    if (prompt.update(MonitorState::RegistrationRejected) ||
        prompt.update(MonitorState::NetworkError) ||
        prompt.update(MonitorState::RegistrationRejected) ||
        prompt.update(MonitorState::Registered) ||
        !prompt.update(MonitorState::RegistrationRejected))
    {
        std::cerr << "Setup prompt should reopen only after a connection state change\n";
        return 1;
    }

    // Without a phone password: ask for setup at once, even before the box is
    // found, but only once, and look the user up once.
    // An unreadable keyring must not ask for setup. Neither tries to register.
    {
        std::stop_source passwordStop;
        FakeBackend passwordBackend(passwordStop);
        passwordBackend.detections = {ip, "", ip, ip, ip};
        passwordBackend.passwords = {CredentialStore::Status::Failed, CredentialStore::Status::NotFound,
                                     CredentialStore::Status::NotFound, CredentialStore::Status::NotFound};
        passwordBackend.registeredAt = 0;
        passwordBackend.results = {SipRegistrationResult::NetworkError};
        std::vector<MonitorState> passwordStates;
        std::vector<MonitorState> promptedFor;
        SetupPrompt passwordPrompt;
        std::string username;
        ConnectionMonitor passwordMonitor([&](const MonitorStatus& status) {
            if (status.state != MonitorState::Checking)
                passwordStates.push_back(status.state);
            if (passwordPrompt.update(status.state))
                promptedFor.push_back(status.state);
            if (status.state == MonitorState::PasswordMissing)
                username = status.username;
        }, [](const CallInfo&) {});
        passwordMonitor.run(passwordStop.get_token(), passwordBackend);
        if (passwordStates != std::vector<MonitorState>{
                MonitorState::KeyringFailed, MonitorState::PasswordMissing, MonitorState::NotDetected,
                MonitorState::PasswordMissing, MonitorState::PasswordMissing,
                MonitorState::Registering, MonitorState::Registered, MonitorState::NetworkError} ||
            promptedFor != std::vector<MonitorState>{MonitorState::PasswordMissing} ||
            username != "test-user" || passwordBackend.usernameQueries != 1)
        {
            std::cerr << "Unexpected behavior without a phone password\n";
            return 1;
        }
    }

    SetupPrompt timeoutPrompt;
    for (int run = 0; run < 2; ++run)
    {
        std::stop_source timeoutStop;
        FakeBackend timeoutBackend(timeoutStop);
        timeoutBackend.detections = {ip, ip};
        timeoutBackend.results = {SipRegistrationResult::ChallengeTimeout,
                                  SipRegistrationResult::ChallengeTimeout};
        std::vector<MonitorState> timeoutStates;
        int timeoutPrompts = 0;
        std::string detectedUsername;
        ConnectionMonitor timeoutMonitor([&](const MonitorStatus& status) {
            if (status.state != MonitorState::Checking)
                timeoutStates.push_back(status.state);
            if (timeoutPrompt.update(status.state))
                ++timeoutPrompts;
            if (status.state == MonitorState::ChallengeTimeoutSetup)
            {
                detectedUsername = status.username;
                timeoutStop.request_stop();
            }
        }, [](const CallInfo&) {});
        timeoutMonitor.run(timeoutStop.get_token(), timeoutBackend);
        const std::vector<MonitorState> expectedTimeoutStates{
            MonitorState::Registering, MonitorState::ChallengeTimeoutRetry,
            MonitorState::Registering, MonitorState::ChallengeTimeoutSetup
        };
        if (timeoutStates != expectedTimeoutStates ||
            timeoutPrompts != (run == 0 ? 1 : 0) ||
            timeoutBackend.usernameQueries != 1 || detectedUsername != "test-user")
        {
            std::cerr << "Unexpected repeated challenge timeout behavior\n";
            return 1;
        }
    }

    for (int scenario = 0; scenario < 3; ++scenario)
    {
        std::stop_source lookupStop;
        FakeBackend lookupBackend(lookupStop);
        lookupBackend.registeredAt = 99;
        lookupBackend.detections = {ip, ip};
        lookupBackend.results = {SipRegistrationResult::ChallengeTimeout,
                                 SipRegistrationResult::ChallengeTimeout};
        lookupBackend.username = scenario == 0
            ? std::optional<std::string>{""} : std::nullopt;
        lookupBackend.cancelLookup = scenario == 2;
        std::vector<MonitorState> lookupStates;
        std::string username = "not updated";
        ConnectionMonitor lookupMonitor([&](const MonitorStatus& status) {
            if (status.state == MonitorState::ChallengeTimeoutSetup ||
                status.state == MonitorState::NetworkError)
            {
                lookupStates.push_back(status.state);
                username = status.username;
                lookupStop.request_stop();
            }
        }, [](const CallInfo&) {});
        lookupMonitor.run(lookupStop.get_token(), lookupBackend);
        const auto expectedLookup = scenario == 0
            ? std::vector<MonitorState>{MonitorState::ChallengeTimeoutSetup}
            : scenario == 1 ? std::vector<MonitorState>{MonitorState::NetworkError}
                            : std::vector<MonitorState>{};
        if (lookupStates != expectedLookup ||
            (scenario == 0 && !username.empty()) || lookupBackend.usernameQueries != 1)
        {
            std::cerr << "Unexpected login lookup failure or cancellation behavior\n";
            return 1;
        }
    }

    std::stop_source rejectionStop;
    FakeBackend rejectionBackend(rejectionStop);
    rejectionBackend.registeredAt = 99;
    rejectionBackend.detections = {ip, ip};
    rejectionBackend.results = {SipRegistrationResult::Rejected};
    rejectionBackend.username = std::nullopt;
    bool rejectionOffered = false;
    ConnectionMonitor rejectionMonitor([&](const MonitorStatus& status) {
        if (status.state == MonitorState::RegistrationRejected)
        {
            rejectionOffered = status.username.empty();
            rejectionStop.request_stop();
        }
    }, [](const CallInfo&) {});
    rejectionMonitor.run(rejectionStop.get_token(), rejectionBackend);
    if (!rejectionOffered || rejectionBackend.usernameQueries != 1)
    {
        std::cerr << "Explicit rejection should allow manual username entry\n";
        return 1;
    }

    if (timeoutPrompt.update(MonitorState::NetworkError) ||
        timeoutPrompt.update(MonitorState::ChallengeTimeoutSetup) ||
        timeoutPrompt.update(MonitorState::Registered) ||
        !timeoutPrompt.update(MonitorState::ChallengeTimeoutSetup))
    {
        std::cerr << "Timeout setup prompt should reset only after registration\n";
        return 1;
    }

    std::stop_source resetStop;
    FakeBackend resetBackend(resetStop);
    const std::string otherIp = "192.0.2.2";
    resetBackend.registeredAt = 99;
    resetBackend.detections = {ip, ip, ip, otherIp, otherIp, otherIp};
    resetBackend.results = {SipRegistrationResult::ChallengeTimeout,
                            SipRegistrationResult::NetworkError,
                            SipRegistrationResult::ChallengeTimeout,
                            SipRegistrationResult::ChallengeTimeout,
                            SipRegistrationResult::ChallengeTimeout};
    std::vector<MonitorState> resetStates;
    ConnectionMonitor resetMonitor([&](const MonitorStatus& status) {
        if (status.state != MonitorState::Checking &&
            status.state != MonitorState::Registering)
            resetStates.push_back(status.state);
        if (status.state == MonitorState::ChallengeTimeoutSetup)
            resetStop.request_stop();
    }, [](const CallInfo&) {});
    resetMonitor.run(resetStop.get_token(), resetBackend);
    if (resetStates != std::vector<MonitorState>{
            MonitorState::ChallengeTimeoutRetry, MonitorState::NetworkError,
            MonitorState::ChallengeTimeoutRetry, MonitorState::ChallengeTimeoutRetry,
            MonitorState::ChallengeTimeoutSetup})
    {
        std::cerr << "Timeout retry count was not reset after an error or router change\n";
        return 1;
    }
    return 0;
}
