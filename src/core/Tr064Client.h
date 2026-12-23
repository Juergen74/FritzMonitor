#pragma once

#include <chrono>
#include <functional>
#include <string>
#include <string_view>

// The parsed answer to one TR-064 action.
struct Tr064Response
{
    // HTTP status code; 0 when the box could not be reached or the answer
    // was not HTTP at all.
    int httpStatus = 0;

    // UPnP error from a SOAP fault (for example 606 or 866); 0 when none.
    int errorCode = 0;
    std::string errorDescription;

    // The raw HTTP response, headers included.
    std::string raw;

    // HTTP 200 without a SOAP fault.
    bool ok() const { return httpStatus == 200 && errorCode == 0; }

    // Text of the first element with this local name in the body, such as
    // "NewX_AVM-DE_PhoneName". Empty when the element is missing.
    std::string value(std::string_view name) const;

    // True when the body contains an element with this local name, such as
    // "X_AVM-DE_DialNumberResponse".
    bool has(std::string_view name) const;
};

// Sends TR-064 SOAP actions to the FRITZ!Box (port 49000) with HTTP Digest
// authentication. Shared by the phone setup and the dialer.
//
// One instance is meant for one thread at a time.
class Tr064Client
{
public:
    using StatusCallback = std::function<void(const std::string&)>;

    // ip: address to connect to; host: name for the Host header.
    Tr064Client(std::string ip, std::string host, unsigned short port = 49000,
                std::chrono::milliseconds timeout = std::chrono::seconds(5));

    void setCredentials(std::string username, std::string password);
    void clearCredentials();
    bool hasPassword() const { return !password.empty(); }

    const std::string& getIp() const { return ip; }

    // Sends one action and returns the raw HTTP response, or an empty string
    // when the box could not be reached. token is the optional second-factor
    // token from authorizeSecondFactor().
    std::string request(
        const std::string& controlUrl,
        const std::string& serviceType,
        const std::string& action,
        const std::string& arguments,
        const std::string& token = {});

    // Same as request(), parsed.
    Tr064Response call(
        const std::string& controlUrl,
        const std::string& serviceType,
        const std::string& action,
        const std::string& arguments,
        const std::string& token = {});

    // Runs the X_AVM-DE_Auth confirmation on the box itself (dial a code or
    // press a button) after an action failed with error 866. Reports what the
    // user has to do through status and waits up to two minutes.
    bool authorizeSecondFactor(std::string& token, const StatusCallback& status = {});

    // How long authorizeSecondFactor() waits between state checks.
    void setSecondFactorPollInterval(std::chrono::milliseconds interval);

    // Parses a raw HTTP response as returned by request().
    static Tr064Response parse(const std::string& raw);

    // Escapes text for an XML element value.
    static std::string xmlEscape(std::string_view text);

private:
    std::string send(const std::string& httpRequest) const;

    std::string ip;
    std::string host;
    unsigned short port;
    std::chrono::milliseconds timeout;
    std::chrono::milliseconds pollInterval = std::chrono::seconds(2);
    std::string username;
    std::string password;
};
