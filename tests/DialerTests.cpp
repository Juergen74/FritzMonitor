// Tests for the TR-064 client and the FRITZ!Box dialer against a local fake
// box that speaks HTTP Digest and SOAP like the real one.

#include "FakeBox.h"
#include "FritzBoxDialer.h"
#include "Localization.h"
#include "Tr064Client.h"

#include <atomic>
#include <chrono>
#include <functional>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <stop_token>
#include <thread>
#include <vector>

namespace
{
using namespace std::chrono_literals;

constexpr char VOIP_SERVICE[] = "urn:dslforum-org:service:X_VoIP:1";
constexpr char AUTH_SERVICE[] = "urn:dslforum-org:service:X_AVM-DE_Auth:1";

FritzBoxDialer makeDialer(FakeBox& box, const std::string& password = {})
{
    FritzBoxDialer dialer(Tr064Client("127.0.0.1", "fritz.box", box.getPort(), 2s), "FritzMonitor");
    dialer.setCredentials(box.user, password.empty() ? box.password : password);
    return dialer;
}

bool success = true;

void expect(bool condition, const std::string& message)
{
    if (!condition)
    {
        std::cerr << "FAILED: " << message << '\n';
        success = false;
    }
}

using Error = FritzBoxDialer::Error;

std::string phoneName(const std::string& name)
{
    return "<NewX_AVM-DE_PhoneName>" + name + "</NewX_AVM-DE_PhoneName>";
}

// A box with three phones (one is FritzMonitor itself) whose dial helper
// currently rings currentPhone.
std::function<std::string(const Request&)> normalBox(std::string currentPhone)
{
    return [currentPhone](const Request& request) {
        const std::string& action = request.action;
        if (action == "X_AVM-DE_GetPhonePort")
        {
            if (request.body.find("<NewIndex>1</NewIndex>") != std::string::npos)
                return soapOk(VOIP_SERVICE, action, phoneName("FON1: Tom &amp; Jerry"));
            if (request.body.find("<NewIndex>2</NewIndex>") != std::string::npos)
                return soapOk(VOIP_SERVICE, action, phoneName("LAN: FritzMonitor"));
            if (request.body.find("<NewIndex>3</NewIndex>") != std::string::npos)
                return soapOk(VOIP_SERVICE, action, phoneName("DECT: Mobilteil 1"));
            return soapFault(713, "Invalid Array Index");
        }
        if (action == "X_AVM-DE_DialGetConfig")
            return soapOk(VOIP_SERVICE, action, phoneName(currentPhone));
        if (action == "X_AVM-DE_DialSetConfig" || action == "X_AVM-DE_DialNumber" ||
            action == "X_AVM-DE_DialHangup")
            return soapOk(VOIP_SERVICE, action);
        return soapFault(401, "Invalid Action");
    };
}

void testCleanNumber()
{
    const struct
    {
        std::string_view input;
        std::string_view expected;
    } cases[]{
        {"tel:+49-30-5550123", "+49305550123"},
        {"TEL:+49%2030%205550123", "+49305550123"},
        {"tel://0305550123", "0305550123"},
        {"tel://01713920012?handleType=phoneNumber&contactIdentifier=00000000-0000-0000-0000-000000000000",
         "01713920012"},
        {"TEL://+49%20171%203920012?handleType=phoneNumber", "+491713920012"},
        {"tel:0305550123#fragment", "0305550123"},
        {"tel://?handleType=phoneNumber", ""},
        {"tel:+49305550123;phone-context=example.com", "+49305550123"},
        {"tel:%2B49305550123", "+49305550123"},
        {"tel:+49%2", ""},
        {"+49 (0)30 555 01 23", "+49305550123"},
        {"0049 (0)30 5550123", "0049305550123"},
        {"(030) 555-0123", "0305550123"},
        {"030 / 555.01.23", "0305550123"},
        {"  0151\xC2\xA0" "2345678 \n", "01512345678"},
        {"**610", "**610"},
        {"#31#0305550123", "#31#0305550123"},
        {"*31#030", "*31#030"},
        {"5550123", "5550123"},
        {"030+123", ""},
        {"anonymous", ""},
        {"0305550123,1234", ""},
        {"**", ""},
        {"tel:", ""},
        {"", ""},
    };
    for (const auto& test : cases)
    {
        const auto actual = FritzBoxDialer::cleanNumber(test.input);
        expect(actual == test.expected, "cleanNumber('" + std::string(test.input) + "') gave '" +
                                            actual + "', expected '" + std::string(test.expected) + "'");
    }

    // Analog FON ports do not ring before dialing; DECT and IP phones do.
    expect(!FritzBoxDialer::ringsBeforeDialing("FON1: Telefon"), "FON1 should not ring first");
    expect(!FritzBoxDialer::ringsBeforeDialing("FON2: Telefon 1. Etage"), "FON2 should not ring first");
    expect(FritzBoxDialer::ringsBeforeDialing("DECT: Mobilteil 1"), "DECT should ring first");
    expect(FritzBoxDialer::ringsBeforeDialing("LAN/WLAN: iPhone"), "IP phone should ring first");
    expect(FritzBoxDialer::ringsBeforeDialing("Fonbox"), "a name only starting with Fon should ring first");
    expect(std::string_view(FritzBoxDialer::callStartedText("FON2: Telefon 1. Etage")) ==
               "Pick up \"%1\". The FRITZ!Box then dials %2.",
           "FON call text");
    expect(std::string_view(FritzBoxDialer::callStartedText("DECT: Mobilteil 1")) ==
               "\"%1\" is ringing. Pick it up and the FRITZ!Box dials %2.",
           "DECT call text");
}

void testParse()
{
    const auto fault = Tr064Client::parse(soapFault(606, "Action Not Authorized"));
    expect(fault.httpStatus == 500 && fault.errorCode == 606 &&
               fault.errorDescription == "Action Not Authorized" && !fault.ok(),
           "SOAP fault parsed");
    const auto ok = Tr064Client::parse(soapOk(VOIP_SERVICE, "X_AVM-DE_DialGetConfig", phoneName("A &amp; B")));
    expect(ok.ok() && ok.value("NewX_AVM-DE_PhoneName") == "A & B" &&
               ok.has("X_AVM-DE_DialGetConfigResponse") && !ok.has("Missing"),
           "SOAP answer parsed");
    expect(Tr064Client::parse("").httpStatus == 0 && Tr064Client::parse("garbage").httpStatus == 0,
           "no answer parsed as status 0");
    expect(Tr064Client::xmlEscape("a&b<c>\"'") == "a&amp;b&lt;c&gt;&quot;&apos;", "XML escaping");
}

void testListPhones()
{
    FakeBox box;
    box.handler = normalBox("");
    auto dialer = makeDialer(box);
    const auto list = dialer.listPhones();
    expect(list.result.ok(), "listPhones succeeds");
    expect(list.phones == std::vector<std::string>{"FON1: Tom & Jerry", "DECT: Mobilteil 1"},
           "listPhones lists the phones without FritzMonitor itself");
    expect(box.actions().size() == 4, "listPhones stops at the index error");

    FakeBox denied;
    denied.handler = [](const Request&) { return soapFault(606, "Action Not Authorized"); };
    auto deniedDialer = makeDialer(denied);
    const auto deniedList = deniedDialer.listPhones();
    expect(deniedList.result.error == Error::MissingRight && deniedList.phones.empty(),
           "listPhones reports the missing right");

    FakeBox old;
    old.handler = [](const Request&) { return soapFault(401, "Invalid Action"); };
    auto oldDialer = makeDialer(old);
    expect(oldDialer.listPhones().result.error == Error::Refused,
           "listPhones fails when the first index is refused");
}

void testDialChangesPhoneFirst()
{
    FakeBox box;
    box.handler = normalBox("FON1: Tom & Jerry");
    auto dialer = makeDialer(box);
    const auto result = dialer.dial("tel:+49-30-5550123", "DECT: Mobilteil 1");
    expect(result.ok(), "dial succeeds: " + result.detail);
    const auto requests = box.requests();
    expect(box.actions() == std::vector<std::string>{"X_AVM-DE_DialGetConfig", "X_AVM-DE_DialSetConfig",
                                                     "X_AVM-DE_DialNumber"},
           "dial reads, changes and then dials");
    if (requests.size() == 3)
    {
        expect(requests[1].path == "/upnp/control/x_voip" && requests[1].service == VOIP_SERVICE,
               "X_VoIP control URL and service");
        expect(requests[1].body.find(phoneName("DECT: Mobilteil 1")) != std::string::npos,
               "DialSetConfig names the phone");
        expect(requests[2].body.find("<NewX_AVM-DE_PhoneNumber>+49305550123</NewX_AVM-DE_PhoneNumber>") !=
                   std::string::npos,
               "DialNumber sends the cleaned number");
    }

    FakeBox escaped;
    escaped.handler = normalBox("");
    auto escapedDialer = makeDialer(escaped);
    expect(escapedDialer.dial("**610", "FON1: Tom & Jerry").ok(), "dial with an escaped phone name");
    const auto escapedRequests = escaped.requests();
    expect(escapedRequests.size() == 3 &&
               escapedRequests[1].body.find(phoneName("FON1: Tom &amp; Jerry")) != std::string::npos &&
               escapedRequests[2].body.find(">**610<") != std::string::npos,
           "phone name is XML-escaped and box codes stay dialable");
}

void testDialKeepsPhone()
{
    FakeBox box;
    box.handler = normalBox("DECT: Mobilteil 1");
    auto dialer = makeDialer(box);
    expect(dialer.dial("030 5550123", "DECT: Mobilteil 1").ok(), "dial with the current phone");
    expect(box.actions() == std::vector<std::string>{"X_AVM-DE_DialGetConfig", "X_AVM-DE_DialNumber"},
           "dial does not set the phone it already uses");
}

void testDialHelperOff()
{
    // With the dial helper off, the box names "unconfigured" as its phone.
    FakeBox box;
    box.handler = normalBox("unconfigured");
    auto dialer = makeDialer(box);
    expect(dialer.currentPhone().empty(), "currentPhone treats \"unconfigured\" as no phone");
    expect(dialer.dial("030 5550123", "DECT: Mobilteil 1").ok(), "dial with the dial helper off");
    expect(box.actions() == std::vector<std::string>{"X_AVM-DE_DialGetConfig", "X_AVM-DE_DialGetConfig",
                                                     "X_AVM-DE_DialSetConfig", "X_AVM-DE_DialNumber"},
           "dial switches the dial helper on with the phone first");
}

// A box that answers the first DialNumber with 600, as a real box did right
// after its dial helper phone changed.
std::function<std::string(const Request&)> slowBox(std::string currentPhone, int failures)
{
    auto normal = normalBox(std::move(currentPhone));
    auto remaining = std::make_shared<std::atomic<int>>(failures);
    return [normal, remaining](const Request& request) {
        if (request.action == "X_AVM-DE_DialNumber" && remaining->fetch_sub(1) > 0)
            return soapFault(600, "Argument Value Invalid");
        return normal(request);
    };
}

void testDialRetriesAfterPhoneChange()
{
    FakeBox box;
    box.handler = slowBox("FON1: Tom & Jerry", 1);
    auto dialer = makeDialer(box);
    const auto result = dialer.dial("030 5550123", "DECT: Mobilteil 1");
    expect(result.ok(), "dial retries a 600 right after changing the phone: " + result.detail);
    expect(box.actions() == std::vector<std::string>{"X_AVM-DE_DialGetConfig", "X_AVM-DE_DialSetConfig",
                                                     "X_AVM-DE_DialNumber", "X_AVM-DE_DialNumber"},
           "one retry after the change");

    FakeBox unchanged;
    unchanged.handler = slowBox("DECT: Mobilteil 1", 1);
    auto unchangedDialer = makeDialer(unchanged);
    expect(unchangedDialer.dial("030 5550123", "DECT: Mobilteil 1").error == Error::DialHelperOff,
           "a 600 without a phone change is reported");
    expect(unchanged.actions() == std::vector<std::string>{"X_AVM-DE_DialGetConfig", "X_AVM-DE_DialNumber"},
           "no retry when the phone did not change");
}

void testDialErrors()
{
    {
        FakeBox box;
        box.handler = normalBox("");
        auto dialer = makeDialer(box, "wrong");
        const auto result = dialer.dial("0305550123", "DECT: Mobilteil 1");
        expect(result.error == Error::LoginRejected, "wrong password is LoginRejected");
        expect(box.actions().empty(), "nothing is done with a rejected login");
    }
    {
        FakeBox box;
        box.handler = [](const Request&) { return soapFault(606, "Action Not Authorized"); };
        auto dialer = makeDialer(box);
        expect(dialer.dial("0305550123", "DECT: Mobilteil 1").error == Error::MissingRight,
               "606 is MissingRight");
        expect(box.actions().size() == 1, "dial stops after the missing right");
    }
    {
        FakeBox box;
        const auto normal = normalBox("");
        box.handler = [normal](const Request& request) {
            if (request.action == "X_AVM-DE_DialSetConfig")
                return soapFault(714, "No Such Entry In Array");
            return normal(request);
        };
        auto dialer = makeDialer(box);
        expect(dialer.dial("0305550123", "FON9: Gone").error == Error::PhoneUnknown,
               "a refused phone is PhoneUnknown");
        expect(box.actions().size() == 2, "no DialNumber after a refused phone");
    }
    {
        FakeBox box;
        const auto normal = normalBox("DECT: Mobilteil 1");
        box.handler = [normal](const Request& request) {
            if (request.action == "X_AVM-DE_DialNumber")
                return soapFault(501, "Action Failed");
            return normal(request);
        };
        auto dialer = makeDialer(box);
        const auto result = dialer.dial("0305550123", "DECT: Mobilteil 1");
        expect(result.error == Error::DialHelperOff, "a refused DialNumber is DialHelperOff");
        expect(result.detail.find("501") != std::string::npos, "detail names the box error");
    }
    {
        // A box without DialGetConfig still gets the phone set.
        FakeBox box;
        const auto normal = normalBox("");
        box.handler = [normal](const Request& request) {
            if (request.action == "X_AVM-DE_DialGetConfig")
                return soapFault(401, "Invalid Action");
            return normal(request);
        };
        auto dialer = makeDialer(box);
        expect(dialer.dial("0305550123", "DECT: Mobilteil 1").ok(), "dial without DialGetConfig");
        expect(box.actions().size() == 3, "phone set when the current one is unknown");
    }
    {
        FakeBox box;
        box.handler = normalBox("");
        auto dialer = makeDialer(box);
        expect(dialer.dial("anonymous", "DECT: Mobilteil 1").error == Error::InvalidNumber,
               "invalid number");
        expect(dialer.dial("0305550123", "").error == Error::PhoneUnknown, "empty phone name");
        expect(dialer.dial("0305550123", "LAN: FritzMonitor").error == Error::PhoneUnknown,
               "FritzMonitor itself cannot ring");
        expect(box.actions().empty(), "invalid input sends nothing");
    }
    {
        FakeBox box;
        box.handler = normalBox("");
        FritzBoxDialer dialer(Tr064Client("127.0.0.1", "fritz.box", box.getPort(), 2s), "FritzMonitor");
        expect(dialer.dial("0305550123", "DECT: Mobilteil 1").error == Error::MissingLogin,
               "no password is MissingLogin");
        FritzBoxDialer undetected(Tr064Client("", "fritz.box", box.getPort(), 2s), "FritzMonitor", false);
        undetected.setCredentials("user", "password");
        expect(undetected.dial("0305550123", "DECT: Mobilteil 1").error == Error::BoxNotFound &&
                   undetected.listPhones().result.error == Error::BoxNotFound,
               "no box is BoxNotFound");
        expect(box.actions().empty(), "nothing sent without login or box");
    }
    {
        // A port nobody listens on.
        unsigned short closedPort = 0;
        {
            FakeBox gone;
            closedPort = gone.getPort();
        }
        FritzBoxDialer dialer(Tr064Client("127.0.0.1", "fritz.box", closedPort, 1s), "FritzMonitor");
        dialer.setCredentials("user", "password");
        expect(dialer.dial("0305550123", "DECT: Mobilteil 1").error == Error::NetworkError,
               "unreachable box is NetworkError");
    }
}

// The box asks for a confirmation when the ringing phone changes.
void testSecondFactor(bool confirm)
{
    FakeBox box;
    const auto normal = normalBox("FON1: Tom & Jerry");
    box.handler = [normal, confirm](const Request& request) {
        if (request.service == AUTH_SERVICE && request.action == "SetConfig")
            return soapOk(AUTH_SERVICE, "SetConfig",
                          "<NewToken>tok123</NewToken><NewState>waitingforauth</NewState>"
                          "<NewMethods>button,dtmf;*1234</NewMethods>");
        if (request.service == AUTH_SERVICE && request.action == "GetState")
            return soapOk(AUTH_SERVICE, "GetState",
                          std::string("<NewState>") + (confirm ? "authenticated" : "failure") + "</NewState>");
        if (request.action == "X_AVM-DE_DialSetConfig" &&
            request.body.find("<avm:token xmlns:avm=\"avm.de\" s:mustUnderstand=\"1\">tok123</avm:token>") ==
                std::string::npos)
            return soapFault(866, "second factor authentication required");
        return normal(request);
    };
    auto dialer = makeDialer(box);
    std::vector<std::string> statuses;
    dialer.setStatusCallback([&](const std::string& status) { statuses.push_back(status); });

    const auto result = dialer.dial("0305550123", "DECT: Mobilteil 1");
    if (confirm)
    {
        expect(result.ok(), "dial after the confirmation: " + result.detail);
        expect(box.actions() == std::vector<std::string>{"X_AVM-DE_DialGetConfig", "X_AVM-DE_DialSetConfig",
                                                         "SetConfig", "GetState", "X_AVM-DE_DialSetConfig",
                                                         "X_AVM-DE_DialNumber"},
               "confirmation runs between the two DialSetConfig calls");
        bool askedToDial = false;
        for (const auto& status : statuses)
            askedToDial = askedToDial || status.find("*1234") != std::string::npos;
        expect(askedToDial, "the user is told which code to dial");
    }
    else
    {
        expect(result.error == Error::SecondFactorFailed, "failed confirmation is SecondFactorFailed");
        expect(box.actions().back() == "GetState", "no dialing after a failed confirmation");
    }
}

void testHangUp()
{
    FakeBox box;
    box.handler = normalBox("");
    auto dialer = makeDialer(box);
    expect(dialer.hangUp().ok() && box.actions() == std::vector<std::string>{"X_AVM-DE_DialHangup"},
           "hangUp sends DialHangup");

    FakeBox idle;
    idle.handler = [](const Request&) { return soapFault(501, "Action Failed"); };
    auto idleDialer = makeDialer(idle);
    expect(idleDialer.hangUp().error == Error::Refused, "hangUp without a call is Refused");
}

void testUsePhone()
{
    FakeBox box;
    box.handler = normalBox("FON1: Tom & Jerry");
    auto dialer = makeDialer(box);
    expect(dialer.usePhone("DECT: Mobilteil 1").ok(), "usePhone succeeds");
    expect(box.actions() == std::vector<std::string>{"X_AVM-DE_DialGetConfig", "X_AVM-DE_DialSetConfig"},
           "usePhone changes the phone without dialing");

    FakeBox same;
    same.handler = normalBox("DECT: Mobilteil 1");
    auto sameDialer = makeDialer(same);
    expect(sameDialer.usePhone("DECT: Mobilteil 1").ok() &&
               same.actions() == std::vector<std::string>{"X_AVM-DE_DialGetConfig"},
           "usePhone leaves the current phone alone");
    expect(sameDialer.currentPhone() == "DECT: Mobilteil 1", "currentPhone reads the dial helper phone");
    expect(sameDialer.usePhone("").error == Error::PhoneUnknown &&
               sameDialer.usePhone("LAN: FritzMonitor").error == Error::PhoneUnknown,
           "usePhone refuses no phone and FritzMonitor itself");
}

void testDescriptions()
{
    for (const auto error : {Error::BoxNotFound, Error::MissingLogin, Error::LoginRejected,
                             Error::MissingRight, Error::DialHelperOff, Error::PhoneUnknown,
                             Error::InvalidNumber, Error::SecondFactorFailed, Error::NetworkError,
                             Error::Refused})
    {
        Localization::setLanguage("en");
        const auto english = FritzBoxDialer::describe(error);
        Localization::setLanguage("de");
        const auto german = FritzBoxDialer::describe(error);
        expect(!english.empty() && !german.empty() && english != german,
               "error text with a German translation: " + english);
    }
    Localization::setLanguage("en");
    expect(FritzBoxDialer::describe(Error::None).empty(), "no text without an error");
}
}

int main()
{
    testCleanNumber();
    testParse();
    testListPhones();
    testDialChangesPhoneFirst();
    testDialKeepsPhone();
    testDialHelperOff();
    testDialRetriesAfterPhoneChange();
    testDialErrors();
    testSecondFactor(true);
    testSecondFactor(false);
    testHangUp();
    testUsePhone();
    testDescriptions();
    if (!success)
        return 1;
    std::cout << "Dialer tests passed\n";
    return 0;
}
