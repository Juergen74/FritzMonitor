#include "FritzBoxDialer.h"
#include "Localization.h"
#include "PhoneNumber.h"

#include <algorithm>
#include <cctype>
#include <iostream>
#include <thread>
#include <utility>

namespace
{
    constexpr char VOIP_CONTROL_URL[] = "/upnp/control/x_voip";
    constexpr char VOIP_SERVICE_TYPE[] = "urn:dslforum-org:service:X_VoIP:1";

    // The box lists its phones from index 1; stop long before any real limit.
    constexpr int MAX_PHONES = 40;

    // Right after the dial helper phone changed, the box answered DialNumber
    // with "600 Argument Value Invalid" on a real FRITZ!Box (Dec 2026) and
    // took the same call a few seconds later. Retry that case briefly.
    constexpr int DIAL_RETRIES_AFTER_CHANGE = 3;
    constexpr auto DIAL_RETRY_DELAY = std::chrono::seconds(1);
    constexpr int ARGUMENT_VALUE_INVALID = 600;

    // With the dial helper off, DialGetConfig names this instead of a phone.
    bool isNoPhone(std::string_view name)
    {
        return name.empty() || name == "unconfigured";
    }

    int hexValue(char ch)
    {
        if (ch >= '0' && ch <= '9')
            return ch - '0';
        if (ch >= 'a' && ch <= 'f')
            return ch - 'a' + 10;
        if (ch >= 'A' && ch <= 'F')
            return ch - 'A' + 10;
        return -1;
    }

    // Decodes %XX escapes from a URI; returns false for a broken escape.
    bool percentDecode(std::string_view text, std::string& decoded)
    {
        decoded.clear();
        for (std::size_t i = 0; i < text.size(); ++i)
        {
            if (text[i] != '%')
            {
                decoded += text[i];
                continue;
            }
            if (i + 2 >= text.size())
                return false;
            const int high = hexValue(text[i + 1]);
            const int low = hexValue(text[i + 2]);
            if (high < 0 || low < 0)
                return false;
            decoded += static_cast<char>(high * 16 + low);
            i += 2;
        }
        return true;
    }
}

FritzBoxDialer::FritzBoxDialer(const FritzBox& box)
    : FritzBoxDialer(Tr064Client(box.getIp(), box.getHost()), box.getSipPhoneName(), box.isDetected())
{
}

FritzBoxDialer::FritzBoxDialer(Tr064Client client, std::string ownPhoneName, bool boxDetected)
    : client(std::move(client)),
      ownPhoneName(std::move(ownPhoneName)),
      boxDetected(boxDetected)
{
}

void FritzBoxDialer::setCredentials(std::string username, std::string password)
{
    client.setCredentials(std::move(username), std::move(password));
}

void FritzBoxDialer::setStatusCallback(StatusCallback callback)
{
    statusCallback = std::move(callback);
}

// ============================================================
// Helpers
// ============================================================

FritzBoxDialer::Result FritzBoxDialer::check() const
{
    if (!boxDetected || client.getIp().empty())
        return {Error::BoxNotFound, "no FRITZ!Box detected"};
    if (!client.hasPassword())
        return {Error::MissingLogin, "no password set"};
    return {};
}

// One X_VoIP action; runs the confirmation on the box when it asks for one
// (error 866) and repeats the action with the token.
Tr064Response FritzBoxDialer::voip(const std::string& action, const std::string& arguments)
{
    auto response = client.call(VOIP_CONTROL_URL, VOIP_SERVICE_TYPE, action, arguments);
    if (response.errorCode != 866)
        return response;

    std::cout << action << " needs a confirmation on the FRITZ!Box.\n";
    std::string token;
    if (!client.authorizeSecondFactor(token, statusCallback))
        return response; // Still 866: reported as SecondFactorFailed.
    return client.call(VOIP_CONTROL_URL, VOIP_SERVICE_TYPE, action, arguments, token);
}

FritzBoxDialer::Result FritzBoxDialer::failure(const Tr064Response& response, Error fallback)
{
    std::string detail;
    if (response.httpStatus == 0)
        detail = "no answer from the FRITZ!Box";
    else
    {
        detail = "HTTP " + std::to_string(response.httpStatus);
        if (response.errorCode != 0)
            detail += ", error " + std::to_string(response.errorCode) +
                      (response.errorDescription.empty() ? "" : ": " + response.errorDescription);
    }

    Error error = fallback;
    if (response.httpStatus == 0)
        error = Error::NetworkError;
    else if (response.httpStatus == 401)
        error = Error::LoginRejected;
    else if (response.errorCode == 606)
        error = Error::MissingRight;
    else if (response.errorCode == 866 || response.errorCode == 867 || response.errorCode == 868)
        error = Error::SecondFactorFailed;

    std::cerr << "FRITZ!Box dialer: " << detail << '\n';
    return {error, detail};
}

// FritzMonitor's own IP phone, listed by the box as "FritzMonitor" or with a
// port prefix such as "LAN: FritzMonitor". Ringing it would be useless.
bool FritzBoxDialer::isOwnPhone(std::string_view phoneName) const
{
    if (ownPhoneName.empty())
        return false;
    if (phoneName == ownPhoneName)
        return true;
    const auto colon = phoneName.find(": ");
    return colon != std::string_view::npos && phoneName.substr(colon + 2) == ownPhoneName;
}

// ============================================================
// Actions
// ============================================================

FritzBoxDialer::PhoneList FritzBoxDialer::listPhones()
{
    PhoneList list;
    if (list.result = check(); !list.result.ok())
        return list;

    for (int index = 1; index <= MAX_PHONES; ++index)
    {
        const auto response = voip("X_AVM-DE_GetPhonePort",
                                   "<NewIndex>" + std::to_string(index) + "</NewIndex>");
        if (!response.ok())
        {
            // The list ends with an index error; anything on the first index,
            // and a lost connection or login anywhere, is a real failure.
            const auto result = failure(response, Error::Refused);
            const bool endOfList = index > 1 && result.error == Error::Refused;
            if (!endOfList)
            {
                list.result = result;
                list.phones.clear();
            }
            break;
        }

        const std::string name = response.value("NewX_AVM-DE_PhoneName");
        if (name.empty())
            break;
        if (!isOwnPhone(name))
            list.phones.push_back(name);
    }
    return list;
}

std::string FritzBoxDialer::currentPhone()
{
    if (!check().ok())
        return {};
    const auto current = voip("X_AVM-DE_DialGetConfig", "");
    if (!current.ok())
        return {};
    std::string name = current.value("NewX_AVM-DE_PhoneName");
    return isNoPhone(name) ? std::string{} : name;
}

FritzBoxDialer::Result FritzBoxDialer::usePhone(const std::string& phoneName)
{
    bool changed = false;
    return selectPhone(phoneName, changed);
}

FritzBoxDialer::Result FritzBoxDialer::selectPhone(const std::string& phoneName, bool& changed)
{
    changed = false;
    // An empty name would switch the dial helper off.
    if (phoneName.empty() || isOwnPhone(phoneName))
        return {Error::PhoneUnknown, "no usable phone selected"};

    if (auto result = check(); !result.ok())
        return result;

    // Only change the ringing phone when needed: changing it may ask for a
    // confirmation on the box.
    const auto current = voip("X_AVM-DE_DialGetConfig", "");
    if (current.ok())
    {
        if (current.value("NewX_AVM-DE_PhoneName") == phoneName)
            return {};
    }
    else if (auto result = failure(current, Error::Refused); result.error != Error::Refused)
    {
        return result; // Network, login or rights: the next action would fail the same way.
    }

    const auto response = voip("X_AVM-DE_DialSetConfig",
        "<NewX_AVM-DE_PhoneName>" + Tr064Client::xmlEscape(phoneName) +
        "</NewX_AVM-DE_PhoneName>");
    if (!response.ok())
        return failure(response, Error::PhoneUnknown);
    changed = true;
    return {};
}

FritzBoxDialer::Result FritzBoxDialer::dial(std::string_view number, const std::string& phoneName)
{
    const std::string cleaned = cleanNumber(number);
    if (cleaned.empty())
        return {Error::InvalidNumber, "not a dialable number"};

    bool changed = false;
    if (auto result = selectPhone(phoneName, changed); !result.ok())
        return result;

    const std::string arguments =
        "<NewX_AVM-DE_PhoneNumber>" + Tr064Client::xmlEscape(cleaned) + "</NewX_AVM-DE_PhoneNumber>";
    auto dialed = voip("X_AVM-DE_DialNumber", arguments);
    for (int retry = 0; changed && retry < DIAL_RETRIES_AFTER_CHANGE &&
                        dialed.errorCode == ARGUMENT_VALUE_INVALID;
         ++retry)
    {
        std::this_thread::sleep_for(DIAL_RETRY_DELAY);
        dialed = voip("X_AVM-DE_DialNumber", arguments);
    }
    if (!dialed.ok())
        return failure(dialed, Error::DialHelperOff);

    std::cout << "FRITZ!Box dial helper is calling via " << phoneName << ".\n";
    return {};
}

FritzBoxDialer::Result FritzBoxDialer::hangUp()
{
    if (auto result = check(); !result.ok())
        return result;

    const auto response = voip("X_AVM-DE_DialHangup", "");
    if (!response.ok())
        return failure(response, Error::Refused);
    return {};
}

// ============================================================
// Number cleanup
// ============================================================

bool FritzBoxDialer::ringsBeforeDialing(std::string_view phoneName)
{
    // Analog ports are listed as "FON1: Telefon", "FON2: ...".
    while (!phoneName.empty() && std::isspace(static_cast<unsigned char>(phoneName.front())))
        phoneName.remove_prefix(1);
    if (phoneName.size() < 4)
        return true;
    const bool fon = std::equal(phoneName.begin(), phoneName.begin() + 3, "FON", [](char a, char b) {
        return std::toupper(static_cast<unsigned char>(a)) == b;
    });
    return !(fon && std::isdigit(static_cast<unsigned char>(phoneName[3])));
}

const char* FritzBoxDialer::callStartedText(std::string_view phoneName)
{
    return ringsBeforeDialing(phoneName)
        ? "\"%1\" is ringing. Pick it up and the FRITZ!Box dials %2."
        : "Pick up \"%1\". The FRITZ!Box then dials %2.";
}

std::string FritzBoxDialer::cleanNumber(std::string_view number)
{
    // Trim surrounding white space.
    while (!number.empty() && std::isspace(static_cast<unsigned char>(number.front())))
        number.remove_prefix(1);
    while (!number.empty() && std::isspace(static_cast<unsigned char>(number.back())))
        number.remove_suffix(1);

    // tel: URI (RFC 3966): drop the scheme, decode %XX, drop parameters
    // such as ";phone-context=...". Apple Contacts sends
    // "tel://<number>?handleType=phoneNumber&contactIdentifier=...", so a
    // query or fragment is dropped as well.
    std::string text;
    if (number.size() >= 4 &&
        std::equal(number.begin(), number.begin() + 4, "tel:", [](char a, char b) {
            return std::tolower(static_cast<unsigned char>(a)) == b;
        }))
    {
        number.remove_prefix(4);
        if (number.starts_with("//"))
            number.remove_prefix(2);
        if (const auto query = number.find_first_of("?#"); query != std::string_view::npos)
            number = number.substr(0, query);
        if (!percentDecode(number, text))
            return {};
        if (const auto parameters = text.find(';'); parameters != std::string::npos)
            text.erase(parameters);
    }
    else
    {
        text = number;
    }

    std::string compact = PhoneNumber::stripSeparators(text);

    // "+49 (0)30 ..." means "+49 30 ...": the 0 is only dialed nationally.
    const bool international = compact.starts_with('+') || compact.starts_with("00");
    if (international)
    {
        for (auto position = compact.find("(0)"); position != std::string::npos;
             position = compact.find("(0)"))
            compact.erase(position, 3);
    }
    std::erase(compact, '(');
    std::erase(compact, ')');

    bool hasDigit = false;
    for (std::size_t i = 0; i < compact.size(); ++i)
    {
        const char ch = compact[i];
        if (ch >= '0' && ch <= '9')
            hasDigit = true;
        else if (ch == '+' ? i != 0 : (ch != '*' && ch != '#'))
            return {};
    }
    return hasDigit ? compact : std::string{};
}

// ============================================================
// User-facing errors
// ============================================================

std::string FritzBoxDialer::describe(Error error)
{
    switch (error)
    {
        case Error::None:
            return {};
        case Error::BoxNotFound:
            return Localization::tr("No FRITZ!Box detected.");
        case Error::MissingLogin:
            return Localization::tr("Enter your FRITZ!Box username and password.");
        case Error::LoginRejected:
            return Localization::tr("The FRITZ!Box rejected the username or password.");
        case Error::MissingRight:
            return Localization::tr("This FRITZ!Box user is not allowed to use the phone functions.");
        case Error::DialHelperOff:
            return Localization::tr("The FRITZ!Box did not start the call. Check that the dial helper (Wählhilfe) is switched on.");
        case Error::PhoneUnknown:
            return Localization::tr("The FRITZ!Box does not know the phone to ring. Please pick it again.");
        case Error::InvalidNumber:
            return Localization::tr("This is not a phone number that can be dialed.");
        case Error::SecondFactorFailed:
            return Localization::tr("The confirmation on the FRITZ!Box did not succeed.");
        case Error::NetworkError:
            return Localization::tr("Could not reach the FRITZ!Box.");
        case Error::Refused:
            return Localization::tr("The FRITZ!Box refused the request.");
    }
    return {};
}
