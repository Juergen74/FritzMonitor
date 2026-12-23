#pragma once

#include "FritzBox.h"
#include "SipClient.h"
#include "Tr064Client.h"

#include <string>
#include <functional>
#include <chrono>
#include <optional>
#include <stop_token>

// Sets up the one FritzMonitor IP phone that all computers on a FRITZ!Box
// share.
//
// The phone's password is random. The box never hands out an IP phone's
// password, so the first computer also stores it on the box, in the ExtraID
// of an empty phone book named "FritzMonitor". Every further computer logs in
// the same way and reads it from there. That phone book is what counts: a
// phone that does not accept its password is given that password again.
class FritzBoxSetup
{
public:
    // The box keeps 16 characters of a phone book's ExtraID.
    static constexpr std::size_t phonePasswordLength = 16;

    explicit FritzBoxSetup(FritzBox& box, unsigned short tr064Port = 49000);
    
    using StatusCallback = std::function<void(const std::string&)>;
    void setStatusCallback(StatusCallback callback);

    // Stores the phone password on this computer (the system keyring) once the
    // phone is ready. Returns false when that failed; setup then fails too.
    using PasswordSaver = std::function<bool(const std::string&)>;
    void setPhonePasswordSaver(PasswordSaver saver);

    // Tries a phone password on the box. The default registers over SIP, so
    // nothing else may be registered from this computer during setup.
    using RegistrationCheck = std::function<SipRegistrationResult(const std::string&)>;
    void setRegistrationCheck(RegistrationCheck check);

    static std::string generatePhonePassword();

    std::optional<std::string> getDefaultUsername(std::stop_token stop = {});
    static std::optional<std::string> getDefaultUsername(
        const std::string& ip, unsigned short port, std::stop_token stop,
        std::chrono::milliseconds timeout);
    
    bool initialize(
        const std::string& username,
        const std::string& password
    );

private:
    bool initializePhone();
    int findFreeClientIndex();
    bool findMonitorPhone(int& clientIndex);
    bool createMonitorPhone(const std::string& phonePassword);
    bool writeMonitorPhone(int clientIndex, const std::string& phonePassword);

    // Looks for the shared phone password on the box. Returns false when the
    // phone books could not be read; phonePassword stays empty when there is
    // none yet.
    bool findSharedPassword(std::string& phonePassword);
    bool storeSharedPassword(std::string& phonePassword);

    std::string soapRequest(
        const std::string& controlUrl,
        const std::string& serviceType,
        const std::string& action,
        const std::string& arguments,
        const std::string& token = {});

    bool authorizeSecondFactor(std::string& token);
    Tr064Client client() const;

    FritzBox& box;
    unsigned short tr064Port;
    std::string username;
    std::string password;
    
    StatusCallback statusCallback;
    PasswordSaver savePhonePassword;
    RegistrationCheck checkRegistration;
    void reportStatus(const std::string& message) const;
};
