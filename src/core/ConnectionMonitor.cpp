#include "ConnectionMonitor.h"

#include "FritzBox.h"
#include "FritzBoxConnection.h"
#include "FritzBoxSetup.h"

#include <chrono>
#include <condition_variable>
#include <iostream>
#include <memory>
#include <mutex>
#include <utility>

namespace
{
class FritzBoxMonitorBackend : public ConnectionMonitorBackend
{
public:
    explicit FritzBoxMonitorBackend(ConnectionMonitor::PasswordLoader loader)
        : loader(std::move(loader))
    {
    }

    CredentialStore::Status loadPassword() override
    {
        if (!password.empty())
            return CredentialStore::Status::Ok;
        if (!loader)
            return CredentialStore::Status::NotFound;

        const auto stored = loader(mayAsk);
        if (stored.status == CredentialStore::Status::Failed)
        {
            if (mayAsk)
                std::cerr << "Could not read the phone password: " << stored.detail << '\n';
            mayAsk = false;
        }
        password = stored.password;
        return stored.status;
    }

    std::string detect() override
    {
        if (!box)
            box = std::make_unique<FritzBox>();
        else
            box->refreshDetection();
        return box->isDetected() ? box->getIp() : std::string{};
    }

    SipRegistrationResult monitor(
        const std::string& ip, std::stop_token stop,
        const std::function<void()>& registered,
        const std::function<void(const CallInfo&)>& call) override
    {
        using namespace std::chrono_literals;
        FritzBoxConnection connection(*box);
        if (!connection.open())
            return SipRegistrationResult::NetworkError;

        SipClient client(connection);
        std::stop_callback stopClient(stop, [&client] { client.stop(); });
        if (stop.stop_requested())
            return SipRegistrationResult::NetworkError;
        client.setIncomingCallCallback(call);
        const auto result = client.registerUser(box->getSipUsername(), password);
        if (result != SipRegistrationResult::Success || stop.stop_requested())
            return result;

        registered();
        auto nextDetection = std::chrono::steady_clock::now() + 30s;
        return client.run([&] {
            if (std::chrono::steady_clock::now() < nextDetection)
                return true;
            nextDetection = std::chrono::steady_clock::now() + 30s;
            return detect() == ip;
        });
    }

    std::optional<std::string> defaultUsername(std::stop_token stop) override
    {
        return FritzBoxSetup(*box).getDefaultUsername(stop);
    }

    void wait(std::stop_token stop) override
    {
        std::mutex mutex;
        std::condition_variable_any wake;
        std::unique_lock lock(mutex);
        wake.wait_for(lock, stop, std::chrono::seconds(5), [] { return false; });
    }

private:
    std::unique_ptr<FritzBox> box;
    ConnectionMonitor::PasswordLoader loader;
    std::string password;
    bool mayAsk = true;
};
}

bool SetupPrompt::update(MonitorState state)
{
    if (state == MonitorState::PasswordMissing ||
        state == MonitorState::RegistrationRejected ||
        state == MonitorState::ChallengeTimeoutSetup)
    {
        if (shown)
            return false;
        shown = true;
        return true;
    }
    if (state == MonitorState::Registered)
        shown = false;
    return false;
}

ConnectionMonitor::ConnectionMonitor(StatusCallback status, CallCallback call,
                                     PasswordLoader loadPassword)
    : status(std::move(status)), call(std::move(call)), loadPassword(std::move(loadPassword))
{
}

void ConnectionMonitor::run(std::stop_token stop)
{
    FritzBoxMonitorBackend backend(loadPassword);
    run(stop, backend);
}

void ConnectionMonitor::run(std::stop_token stop, ConnectionMonitorBackend& backend)
{
    bool rejectionReported = false;
    std::string rejectedIp;
    std::string detectedUsername;
    std::string timeoutIp;
    std::string missingIp;
    bool missingReported = false;
    int consecutiveTimeouts = 0;
    while (!stop.stop_requested())
    {
        status({MonitorState::Checking, {}});
        // Ask for setup before looking for the box: the lookup and the wait
        // for its login page can take seconds.
        const auto password = backend.loadPassword();
        if (stop.stop_requested())
            break;
        if (password == CredentialStore::Status::NotFound && !missingReported)
        {
            missingReported = true;
            status({MonitorState::PasswordMissing, {}});
        }

        const auto ip = backend.detect();
        if (stop.stop_requested())
            break;
        if (ip.empty())
        {
            rejectionReported = false;
            consecutiveTimeouts = 0;
            status({MonitorState::NotDetected, {}});
            backend.wait(stop);
            continue;
        }

        if (password != CredentialStore::Status::Ok)
        {
            rejectionReported = false;
            consecutiveTimeouts = 0;
            if (password == CredentialStore::Status::NotFound)
            {
                if (missingIp != ip)
                {
                    detectedUsername = backend.defaultUsername(stop).value_or("");
                    if (stop.stop_requested())
                        break;
                    missingIp = ip;
                }
                status({MonitorState::PasswordMissing, ip, detectedUsername});
            }
            else
            {
                status({MonitorState::KeyringFailed, ip});
            }
            backend.wait(stop);
            continue;
        }

        status({MonitorState::Registering, ip});
        const auto result = backend.monitor(ip, stop,
            [&] {
                rejectionReported = false;
                consecutiveTimeouts = 0;
                status({MonitorState::Registered, ip});
            }, call);
        if (stop.stop_requested())
            break;

        if (result == SipRegistrationResult::ChallengeTimeout)
        {
            if (timeoutIp != ip)
                consecutiveTimeouts = 0;
            timeoutIp = ip;
            if (consecutiveTimeouts < 2)
                ++consecutiveTimeouts;
        }
        else
        {
            consecutiveTimeouts = 0;
        }

        switch (result)
        {
            case SipRegistrationResult::ChallengeTimeout:
                if (consecutiveTimeouts < 2)
                {
                    status({MonitorState::ChallengeTimeoutRetry, ip});
                }
                else
                {
                    const auto username = backend.defaultUsername(stop);
                    if (stop.stop_requested())
                        break;
                    if (!username)
                    {
                        status({MonitorState::NetworkError, ip});
                        break;
                    }
                    status({MonitorState::ChallengeTimeoutSetup, ip, *username});
                }
                break;
            case SipRegistrationResult::Rejected:
                if (!rejectionReported || rejectedIp != ip)
                {
                    const auto username = backend.defaultUsername(stop);
                    if (stop.stop_requested())
                        break;
                    detectedUsername = username.value_or("");
                    if (backend.detect() != ip)
                    {
                        rejectionReported = false;
                        status({MonitorState::NetworkError, ip});
                        break;
                    }
                    rejectedIp = ip;
                    rejectionReported = true;
                }
                if (!stop.stop_requested())
                    status({MonitorState::RegistrationRejected, ip, detectedUsername});
                break;
            case SipRegistrationResult::ProtocolError:
                rejectionReported = false;
                status({MonitorState::ProtocolError, ip});
                break;
            default:
                rejectionReported = false;
                status({MonitorState::NetworkError, ip});
                break;
        }
        backend.wait(stop);
    }
}
