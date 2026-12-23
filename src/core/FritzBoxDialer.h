#pragma once

#include "FritzBox.h"
#include "Tr064Client.h"

#include <string>
#include <string_view>
#include <vector>

// Places calls through the FRITZ!Box dial helper (Wählhilfe): the box rings
// one of its own phones and, once it is picked up, dials the number.
// Uses the TR-064 X_VoIP service, which needs a FRITZ!Box user with the
// right for phone functions and an individual password.
//
// Calls block until the box answers (a few seconds at most, or up to two
// minutes while waiting for a confirmation on the box), so run them off the
// UI thread. One instance is meant for one thread at a time.
class FritzBoxDialer
{
public:
    enum class Error
    {
        None,
        BoxNotFound,        // No FRITZ!Box detected on the network.
        MissingLogin,       // No password given.
        LoginRejected,      // HTTP 401: wrong user name or password.
        MissingRight,       // UPnP 606: the user may not use phone functions.
        DialHelperOff,      // The box refused to dial (dial helper off or busy).
        PhoneUnknown,       // The phone to ring is unknown, empty or FritzMonitor itself.
        InvalidNumber,      // Nothing dialable is left after cleanup.
        SecondFactorFailed, // The confirmation on the box failed or timed out.
        NetworkError,       // The box did not answer.
        Refused,            // Any other error from the box.
    };

    struct Result
    {
        Error error = Error::None;
        std::string detail; // Technical detail for logs, such as "error 501: ...".
        bool ok() const { return error == Error::None; }
    };

    struct PhoneList
    {
        Result result;
        std::vector<std::string> phones; // For example "DECT: Mobilteil 1".
    };

    using StatusCallback = Tr064Client::StatusCallback;

    // Uses the detected FRITZ!Box on port 49000.
    explicit FritzBoxDialer(const FritzBox& box);

    // Uses the given client; ownPhoneName is FritzMonitor's own IP phone,
    // which is never offered as the phone to ring.
    FritzBoxDialer(Tr064Client client, std::string ownPhoneName, bool boxDetected = true);

    void setCredentials(std::string username, std::string password);

    // Receives what the user has to do when the box asks for a confirmation.
    void setStatusCallback(StatusCallback callback);

    // The phones the dial helper can ring, in the box's order, without
    // FritzMonitor's own IP phone.
    PhoneList listPhones();

    // Lets the box ring phoneName and then dial number. The number is cleaned
    // with cleanNumber() first. The dial helper phone is only changed when it
    // differs from phoneName, so a confirmation on the box comes at most once.
    Result dial(std::string_view number, const std::string& phoneName);

    // The phone the box's dial helper rings now; empty when none is set
    // (the box then says "unconfigured") or the box does not say.
    std::string currentPhone();

    // Makes phoneName the phone the dial helper rings, without dialing. Only
    // changes the box when it rings another phone, so a confirmation on the
    // box (if it asks for one) comes here and not on the next call.
    Result usePhone(const std::string& phoneName);

    // Cancels a call the dial helper is still setting up.
    Result hangUp();

    // Turns a tel: link or a typed number into what the box should dial:
    // strips "tel:" (also "tel://" and a "?..." query, as Apple Contacts
    // sends), spaces, "-", ".", "/", brackets and an optional "(0)"
    // after an international prefix; keeps a leading "+" or "00", "*" and
    // "#". Returns an empty string when the text is not a dialable number.
    static std::string cleanNumber(std::string_view number);

    // A user-facing explanation of an error, in the active language.
    static std::string describe(Error error);

    // Whether the box rings phoneName before dialing. An analog phone
    // ("FON1: ...") does not ring: the box waits for it to be picked up.
    static bool ringsBeforeDialing(std::string_view phoneName);

    // The English text (a Localization key, %1 = phone, %2 = number) to show
    // once dial() started a call through phoneName.
    static const char* callStartedText(std::string_view phoneName);

private:
    Tr064Response voip(const std::string& action, const std::string& arguments);
    Result check() const;
    Result selectPhone(const std::string& phoneName, bool& changed);
    bool isOwnPhone(std::string_view phoneName) const;
    static Result failure(const Tr064Response& response, Error fallback);

    Tr064Client client;
    std::string ownPhoneName;
    bool boxDetected;
    StatusCallback statusCallback;
};
