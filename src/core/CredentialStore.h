#pragma once

#include <string>

// The FRITZ!Box login used for dialing and the password of the shared
// FritzMonitor phone, kept in the system keyring: the Secret Service (GNOME
// Keyring on Linux Mint, through libsecret) on Linux, the login keychain on
// macOS. Never written to a plain file.
//
// There is one of each per user account, stored as separate items. Each call
// may block (the keyring can ask to be unlocked), so call these off the UI
// thread.
namespace CredentialStore
{
    struct Login
    {
        std::string username;
        std::string password;
    };

    enum class Status
    {
        Ok,
        NotFound, // load(): nothing stored. remove(): nothing to remove is Ok.
        Failed,   // The keyring is missing, locked or refused; see detail.
    };

    struct LoadResult
    {
        Status status = Status::NotFound;
        Login login;
        std::string detail;
    };

    // Replaces any stored login with this one.
    Status save(const Login& login, std::string* detail = nullptr);

    LoadResult load();

    // Removes the stored login; Ok when there was none.
    Status remove(std::string* detail = nullptr);

    // The SIP password of the FritzMonitor phone, saved by setup.
    struct PhonePassword
    {
        Status status = Status::NotFound;
        std::string password;
        std::string detail;
    };

    // Replaces any stored phone password with this one.
    Status savePhonePassword(const std::string& password, std::string* detail = nullptr);

    // mayAsk: whether the keyring may ask the user to unlock it. Pass false
    // when retrying, so a user who said no is not asked again and again.
    PhonePassword loadPhonePassword(bool mayAsk = true);
}
