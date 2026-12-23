// Tests the keyring storage of the FRITZ!Box login against a real Secret
// Service: GNOME Keyring on a private session bus with a throwaway home
// directory (see tests/run-with-keyring.sh).

#include "CredentialStore.h"

#include <iostream>
#include <string>

namespace
{
bool success = true;

void expect(bool condition, const std::string& message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        success = false;
    }
}

using CredentialStore::Status;
}

int main()
{
    std::string detail;
    expect(CredentialStore::remove(&detail) == Status::Ok, "remove with nothing stored: " + detail);
    expect(CredentialStore::load().status == Status::NotFound, "nothing stored at first");

    expect(CredentialStore::save({"", "secret"}, &detail) == Status::Failed, "empty username is refused");
    expect(CredentialStore::save({"anna", ""}, &detail) == Status::Failed, "empty password is refused");
    expect(CredentialStore::load().status == Status::NotFound, "nothing stored after refused saves");

    expect(CredentialStore::save({"anna", "Kennwort mit Ümlaut & \"Zeichen\""}, &detail) == Status::Ok,
           "save: " + detail);
    auto loaded = CredentialStore::load();
    expect(loaded.status == Status::Ok && loaded.login.username == "anna" &&
               loaded.login.password == "Kennwort mit Ümlaut & \"Zeichen\"",
           "load returns the saved login: " + loaded.detail);

    expect(CredentialStore::save({"anna", "new"}, &detail) == Status::Ok, "save again: " + detail);
    expect(CredentialStore::save({"mama", "other"}, &detail) == Status::Ok, "save another user: " + detail);
    loaded = CredentialStore::load();
    expect(loaded.status == Status::Ok && loaded.login.username == "mama" && loaded.login.password == "other",
           "only the last login is kept");

    expect(CredentialStore::remove(&detail) == Status::Ok, "remove: " + detail);
    expect(CredentialStore::load().status == Status::NotFound, "nothing stored after remove");

    // The phone password is separate from the login.
    using CredentialStore::loadPhonePassword;
    using CredentialStore::savePhonePassword;
    expect(loadPhonePassword().status == Status::NotFound, "no phone password at first");
    expect(savePhonePassword("", &detail) == Status::Failed, "empty phone password is refused");
    expect(savePhonePassword("first", &detail) == Status::Ok, "save phone password: " + detail);
    expect(savePhonePassword("second", &detail) == Status::Ok, "replace phone password: " + detail);
    expect(CredentialStore::load().status == Status::NotFound, "the phone password is not a login");
    expect(CredentialStore::remove(&detail) == Status::Ok, "remove the login again: " + detail);
    for (const bool mayAsk : {true, false})
    {
        const auto phone = loadPhonePassword(mayAsk);
        expect(phone.status == Status::Ok && phone.password == "second",
               "the phone password survives removing the login: " + phone.detail);
    }

    if (!success)
        return 1;
    std::cout << "Credential store tests passed\n";
    return 0;
}
