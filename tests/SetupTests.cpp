// Tests for setting up the shared FritzMonitor phone: its random password,
// the phone book that shares it, and repairing an existing phone.

#include "FakeBox.h"
#include "FritzBoxSetup.h"

#include <algorithm>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace
{
constexpr char VOIP[] = "urn:dslforum-org:service:X_VoIP:1";
constexpr char ONTEL[] = "urn:dslforum-org:service:X_AVM-DE_OnTel:1";

bool success = true;

void expect(bool condition, const std::string& message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        success = false;
    }
}

std::string argument(const Request& request, const std::string& name)
{
    const auto start = request.body.find("<" + name + ">");
    if (start == std::string::npos)
        return {};
    const auto value = start + name.size() + 2;
    return request.body.substr(value, request.body.find("</" + name + ">", value) - value);
}

struct Phonebook
{
    std::string name;
    std::string extraId;
};

struct Phone
{
    std::string username;
    std::string password;
};

// What the FRITZ!Box keeps; behaves as seen on a real box.
struct BoxState
{
    std::map<int, Phonebook> books{{0, {"Telefonbuch", ""}}};
    std::map<int, Phone> phones{{0, {"laptop", "other"}}};
    int unreadableBook = -1;
    bool refuseAdd = false;
    int loginError = 0;

    std::string answer(const Request& request)
    {
        const auto& action = request.action;
        if (loginError)
            return soapFault(loginError, "Action Failed");
        if (action == "X_AVM-DE_GetNumberOfClients")
            return soapOk(VOIP, action, "<NewX_AVM-DE_NumberOfClients>1</NewX_AVM-DE_NumberOfClients>");
        if (action == "X_AVM-DE_GetClients")
        {
            std::string list = "&lt;List&gt;";
            for (const auto& [index, phone] : phones)
                list += "&lt;Item&gt;&lt;X_AVM-DE_ClientIndex&gt;" + std::to_string(index) +
                        "&lt;/X_AVM-DE_ClientIndex&gt;&lt;X_AVM-DE_ClientUsername&gt;" + phone.username +
                        "&lt;/X_AVM-DE_ClientUsername&gt;&lt;/Item&gt;";
            return soapOk(VOIP, action,
                          "<NewX_AVM-DE_ClientList>" + list + "&lt;/List&gt;</NewX_AVM-DE_ClientList>");
        }
        if (action == "X_AVM-DE_SetClient4")
        {
            phones[std::stoi(argument(request, "NewX_AVM-DE_ClientIndex"))] = {
                argument(request, "NewX_AVM-DE_ClientUsername"),
                argument(request, "NewX_AVM-DE_ClientPassword")};
            return soapOk(VOIP, action, "<NewX_AVM-DE_InternalNumber>620</NewX_AVM-DE_InternalNumber>");
        }
        if (action == "GetPhonebookList")
        {
            std::string ids;
            for (const auto& [id, book] : books)
                ids += (ids.empty() ? "" : ",") + std::to_string(id);
            return soapOk(ONTEL, action, "<NewPhonebookList>" + ids + "</NewPhonebookList>");
        }
        if (action == "GetPhonebook")
        {
            const int id = std::stoi(argument(request, "NewPhonebookID"));
            if (id == unreadableBook)
                return soapFault(820, "Internal Error");
            const auto book = books.find(id);
            if (book == books.end())
                return soapFault(713, "SpecifiedArrayIndexInvalid");
            return soapOk(ONTEL, action,
                          "<NewPhonebookName>" + book->second.name + "</NewPhonebookName>"
                          "<NewPhonebookExtraID>" + book->second.extraId + "</NewPhonebookExtraID>");
        }
        if (action == "AddPhonebook")
        {
            if (refuseAdd)
                return soapFault(820, "Internal Error");
            books[books.rbegin()->first + 1] = {argument(request, "NewPhonebookName"),
                                                argument(request, "NewPhonebookExtraID").substr(0, 16)};
            return soapOk(ONTEL, action);
        }
        return soapFault(401, "Invalid Action");
    }

    // The FritzMonitor phone's password, and how many such phones there are.
    std::string phonePassword(int* count = nullptr) const
    {
        std::string password;
        int found = 0;
        for (const auto& [index, phone] : phones)
            if (phone.username == "fritzmonitorapp")
            {
                password = phone.password;
                ++found;
            }
        if (count)
            *count = found;
        return password;
    }
};

struct Outcome
{
    bool ok = false;
    std::string saved;
    std::string lastStatus;
    std::vector<std::string> actions;

    bool did(const std::string& action) const
    {
        return std::find(actions.begin(), actions.end(), action) != actions.end();
    }
};

// Runs setup as one computer with an empty keyring.
Outcome setUp(BoxState& state, bool keyringWorks = true,
              std::optional<SipRegistrationResult> registration = {},
              const std::string& wrongPassword = {})
{
    FakeBox server;
    server.handler = [&](const Request& request) { return state.answer(request); };

    Outcome outcome;
    FritzBox box("fritz.box", "127.0.0.1");
    FritzBoxSetup setup(box, server.getPort());
    setup.setStatusCallback([&](const std::string& message) { outcome.lastStatus = message; });
    setup.setRegistrationCheck([&](const std::string& password) {
        return registration.value_or(password == state.phonePassword() ? SipRegistrationResult::Success
                                                                      : SipRegistrationResult::Rejected);
    });
    setup.setPhonePasswordSaver([&](const std::string& password) {
        if (keyringWorks)
            outcome.saved = password;
        return keyringWorks;
    });
    outcome.ok = setup.initialize(server.user, wrongPassword.empty() ? server.password : wrongPassword);
    outcome.actions = server.actions();
    return outcome;
}

void testPassword()
{
    const auto first = FritzBoxSetup::generatePhonePassword();
    expect(first.size() == 16 && first != FritzBoxSetup::generatePhonePassword(),
           "phone passwords are random and 16 characters long");
}

void testTwoComputers()
{
    BoxState state;
    const auto first = setUp(state);
    int phones = 0;
    expect(first.ok && first.saved.size() == 16 && first.saved == state.phonePassword(&phones) && phones == 1,
           "the first computer creates the phone and saves its password");
    expect(state.phones.at(0).password == "other", "other phones stay as they are");

    const auto second = setUp(state);
    expect(second.ok && second.saved == first.saved, "the second computer reads the same password");
    expect(!second.did("X_AVM-DE_SetClient4") && !second.did("AddPhonebook"),
           "the second computer changes nothing on the box");
}

void testPhoneWithoutPhonebook()
{
    BoxState state;
    state.phones[3] = {"fritzmonitorapp", "old"};
    state.books[1] = {"FritzMonitor", ""}; // A user's own phone book.
    const auto outcome = setUp(state);
    int phones = 0;
    expect(outcome.ok && outcome.saved == state.phonePassword(&phones) && outcome.saved != "old" && phones == 1,
           "a phone without a shared password gets a new one in place");
    expect(state.books.size() == 3 && state.books[1].extraId.empty(), "the user's phone book is left alone");
}

void testPhonebookWithoutPhone()
{
    BoxState state;
    state.books[1] = {"FritzMonitor", "abcdefghijklmnop"};
    const auto outcome = setUp(state);
    expect(outcome.ok && outcome.saved == "abcdefghijklmnop" && state.phonePassword() == outcome.saved &&
               state.books.size() == 2,
           "a deleted phone comes back with the shared password");
}

void testPhoneWithOtherPassword()
{
    BoxState state;
    state.books[1] = {"FritzMonitor", "abcdefghijklmnop"};
    state.phones[3] = {"fritzmonitorapp", "changed"};

    // A box that does not answer SIP says nothing about the password.
    expect(setUp(state, true, SipRegistrationResult::ChallengeTimeout).ok && state.phonePassword() == "changed",
           "only a rejected password is replaced");

    const auto outcome = setUp(state);
    expect(outcome.ok && state.phonePassword() == "abcdefghijklmnop" && state.books.size() == 2,
           "a phone that rejects the shared password gets it again");
}

void testFailures()
{
    BoxState unreadable;
    unreadable.books[1] = {"FritzMonitor", "abcdefghijklmnop"};
    unreadable.phones[3] = {"fritzmonitorapp", "abcdefghijklmnop"};
    unreadable.unreadableBook = 1;
    const auto read = setUp(unreadable);
    expect(!read.ok && !read.did("AddPhonebook") && !read.did("X_AVM-DE_SetClient4") &&
               read.lastStatus == "Could not read the FRITZ!Box phone books.",
           "an unreadable phone book changes nothing");

    BoxState noRight;
    noRight.loginError = 606;
    expect(setUp(noRight).lastStatus == "This FRITZ!Box user is not allowed to use the phone functions.",
           "a missing right is not reported as a wrong password");
    expect(setUp(noRight, true, {}, "wrong").lastStatus ==
               "Authentication failed. Check your username and password.",
           "a wrong password is reported");

    BoxState refused;
    refused.refuseAdd = true;
    const auto add = setUp(refused);
    expect(!add.ok && !add.did("X_AVM-DE_SetClient4") && add.saved.empty(),
           "no phone is created when its password cannot be shared");

    BoxState locked;
    const auto keyring = setUp(locked, false);
    expect(!keyring.ok && keyring.lastStatus.find("system keyring") != std::string::npos,
           "a keyring failure is reported");
    expect(setUp(locked).ok, "setup works once the keyring does");
}
}

int main()
{
    testPassword();
    testTwoComputers();
    testPhoneWithoutPhonebook();
    testPhonebookWithoutPhone();
    testPhoneWithOtherPassword();
    testFailures();
    if (!success)
        return 1;
    std::cout << "Setup tests passed\n";
    return 0;
}
