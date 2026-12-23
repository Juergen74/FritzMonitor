
#include "SipClient.h"
#include "Utils.h"

#include <chrono>
#include <cctype>
#include <ctime>
#include <iostream>
#include <sstream>
#include <utility>

// ------------------------------------------------------------
// Configuration
// ------------------------------------------------------------

namespace
{
    constexpr int registrationExpiresSeconds = 300;

    bool staleChallenge(std::string value)
    {
        std::string compact;
        for (const unsigned char ch : value)
            if (!std::isspace(ch) && ch != '"')
                compact += static_cast<char>(std::tolower(ch));
        return compact.find("stale=true") != std::string::npos;
    }

    bool isAnonymous(std::string value)
    {
        for (char& ch : value)
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        return value == "anonymous";
    }
}

// ------------------------------------------------------------
// Constructor
// ------------------------------------------------------------

SipClient::SipClient(FritzBoxConnection& connection)
    : connection(connection)
{
}

// ------------------------------------------------------------
// Extract SIP header
// Header names are case-insensitive. Returned values are trimmed.
// Only matches actual header lines.
// ------------------------------------------------------------

std::string SipClient::getHeader(
    const std::string& message,
    const std::string& name)
{
    const std::string prefix = name + ":";

    std::size_t lineStart = 0;

    while (lineStart < message.size())
    {
        const auto lineEnd = message.find("\r\n", lineStart);

        const auto length =
            (lineEnd == std::string::npos)
                ? message.size() - lineStart
                : lineEnd - lineStart;

        const std::string line = message.substr(lineStart, length);

        if (line.size() >= prefix.size())
        {
            bool matches = true;

            for (std::size_t i = 0; i < prefix.size(); ++i)
            {
                const auto actual = static_cast<unsigned char>(line[i]);
                const auto expected = static_cast<unsigned char>(prefix[i]);

                if (std::tolower(actual) != std::tolower(expected))
                {
                    matches = false;
                    break;
                }
            }

            if (matches)
            {
                const std::string value =
                    line.substr(prefix.size());

                const auto first =
                    value.find_first_not_of(" \t\r\n");

                if (first == std::string::npos)
                    return {};

                const auto last =
                    value.find_last_not_of(" \t\r\n");

                return value.substr(first, last - first + 1);
            }
        }

        if (lineEnd == std::string::npos)
            break;

        lineStart = lineEnd + 2;
    }

    return {};
}

// ------------------------------------------------------------
// Extract Digest parameter
// ------------------------------------------------------------

std::string SipClient::getDigestParameter(
    const std::string& header,
    const std::string& parameter)
{
    const std::string search = parameter + "=\"";

    const auto start = header.find(search);

    if (start == std::string::npos)
        return {};

    const auto valueStart = start + search.length();
    const auto end = header.find('"', valueStart);

    if (end == std::string::npos)
        return {};

    return header.substr(valueStart, end - valueStart);
}

// ------------------------------------------------------------
// Send REGISTER
// ------------------------------------------------------------

bool SipClient::sendRegister(
    bool authenticated,
    const std::string& realm,
    const std::string& nonce)
{
    std::ostringstream request;

    const std::string branch =
        "z9hG4bK-fritzmonitor-" + std::to_string(cseq);

    request
        << "REGISTER sip:"
        << connection.getHost()
        << " SIP/2.0\r\n"

        << "Via: SIP/2.0/UDP "
        << connection.getLocalIp()
        << ":"
        << connection.getLocalPort()
        << ";branch=" << branch
        << ";rport\r\n"

        << "Max-Forwards: 70\r\n"

        << "From: <sip:" << username
        << "@"
        << connection.getHost()
        << ">;tag=" << fromTag
        << "\r\n"

        << "To: <sip:" << username
        << "@"
        << connection.getHost()
        << ">\r\n"

        << "Call-ID: " << callId
        << "\r\n"

        << "CSeq: " << cseq
        << " REGISTER\r\n"

        << "Contact: <sip:" << username
        << "@"
        << connection.getLocalIp()
        << ":"
        << connection.getLocalPort()
        << ">\r\n"

        << "Expires: " << registrationExpiresSeconds << "\r\n";

    if (authenticated)
    {
        const std::string uri =
            "sip:" + connection.getHost();

        const std::string ha1 =
            Utils::md5(username + ":" + realm + ":" + password);

        const std::string ha2 =
            Utils::md5("REGISTER:" + uri);

        if (ha1.empty() || ha2.empty())
        {
            std::cerr << "Could not compute SIP Digest credentials.\n";
            return false;
        }

        const std::string response =
            Utils::md5(ha1 + ":" + nonce + ":" + ha2);

        if (response.empty())
        {
            std::cerr << "Could not compute SIP Digest response.\n";
            return false;
        }

        request
            << "Authorization: Digest "
            << "username=\"" << username << "\", "
            << "realm=\"" << realm << "\", "
            << "nonce=\"" << nonce << "\", "
            << "uri=\"" << uri << "\", "
            << "response=\"" << response << "\"\r\n";
    }

    request
        << "User-Agent: FritzMonitor/" FRITZMONITOR_VERSION "\r\n"
        << "Content-Length: 0\r\n"
        << "\r\n";

    if (!connection.send(
            request.str(),
            connection.getFritzBoxIp(),
            connection.getSipPort()))
    {
        std::cerr << "Failed to send REGISTER request.\n";
        return false;
    }

    // Advance only after a successful send.
    ++cseq;

    return true;
}

// ------------------------------------------------------------
// Initial SIP registration
// ------------------------------------------------------------

SipRegistrationResult SipClient::registerUser(
    const std::string& username,
    const std::string& password)
{
    this->username = username;
    this->password = password;

    // Keep the SIP identity stable for the lifetime of this client.
    if (callId.empty())
    {
        const auto timestamp =
            static_cast<long long>(std::time(nullptr));

        callId = "fritzmonitor-" + std::to_string(timestamp);
        fromTag = "fm-" + std::to_string(timestamp);
    }

    // First REGISTER: request a Digest challenge.
    const int challengeCSeq = cseq;
    if (!sendRegister(false))
        return SipRegistrationResult::NetworkError;

    const ReceiveResult result1 = receiveRegisterResponse(challengeCSeq);

    if (result1.status == ReceiveStatus::Timeout)
    {
        std::cerr << "SIP challenge timed out.\n";
        return SipRegistrationResult::ChallengeTimeout;
    }

    if (result1.status == ReceiveStatus::Error)
    {
        std::cerr << "Socket receive error during registration.\n";
        return SipRegistrationResult::NetworkError;
    }

    if (result1.message.rfind("SIP/2.0 403 ", 0) == 0 ||
        result1.message.rfind("SIP/2.0 404 ", 0) == 0)
        return SipRegistrationResult::Rejected;

    if (result1.message.rfind("SIP/2.0 401 ", 0) != 0)
    {
        std::cerr << "Expected a SIP Digest challenge.\n";
        return SipRegistrationResult::ProtocolError;
    }

    const std::string authenticate =
        getHeader(result1.message, "WWW-Authenticate");

    const std::string realm =
        getDigestParameter(authenticate, "realm");

    const std::string nonce =
        getDigestParameter(authenticate, "nonce");

    if (realm.empty() || nonce.empty())
    {
        std::cerr << "Invalid SIP Digest challenge.\n";
        return SipRegistrationResult::ProtocolError;
    }

    digestRealm = realm;
    digestNonce = nonce;

    // Second REGISTER: authenticate using the challenge.
    const int authenticatedCSeq = cseq;
    if (!sendRegister(true, digestRealm, digestNonce))
        return SipRegistrationResult::NetworkError;

    const ReceiveResult result2 = receiveRegisterResponse(authenticatedCSeq);

    if (result2.status == ReceiveStatus::Timeout)
    {
        std::cerr << "Authenticated REGISTER timed out.\n";
        return SipRegistrationResult::NetworkError;
    }

    if (result2.status == ReceiveStatus::Error)
    {
        std::cerr << "Socket receive error during registration.\n";
        return SipRegistrationResult::NetworkError;
    }

    if (result2.message.rfind("SIP/2.0 401 ", 0) == 0 &&
        staleChallenge(getHeader(result2.message, "WWW-Authenticate")))
        return SipRegistrationResult::NetworkError;

    if (result2.message.rfind("SIP/2.0 401 ", 0) == 0 ||
        result2.message.rfind("SIP/2.0 403 ", 0) == 0 ||
        result2.message.rfind("SIP/2.0 404 ", 0) == 0)
    {
        std::cerr << "SIP registration rejected.\n";
        return SipRegistrationResult::Rejected;
    }

    if (result2.message.rfind("SIP/2.0 200 ", 0) != 0)
        return SipRegistrationResult::ProtocolError;

    std::cout << "Registered with the FRITZ!Box.\n";

    return SipRegistrationResult::Success;
}

// ------------------------------------------------------------
// Handle incoming SIP messages
// ------------------------------------------------------------

void SipClient::handleMessage(const std::string& message)
{
    if (message.rfind("INVITE ", 0) == 0)
    {
        handleInvite(message);
    }
    else if (message.rfind("CANCEL ", 0) == 0)
    {
        handleCancel(message);
    }
}

// ------------------------------------------------------------
// Handle INVITE
// ------------------------------------------------------------

void SipClient::handleInvite(const std::string& message)
{
    // Acknowledge receipt, also of a repeated INVITE.
    sendResponse(message, 100, "Trying");

    const CallInfo call = parseCallInfo(message);

    // UDP can deliver the same INVITE more than once; report the call once.
    if (!call.callId.empty() && call.callId == lastCallId)
        return;
    lastCallId = call.callId;

    if (incomingCallCallback)
        incomingCallCallback(call);
}

void SipClient::handleCancel(const std::string& message)
{
    sendResponse(message, 200, "OK");
}

// ------------------------------------------------------------
// Send SIP response
// ------------------------------------------------------------

void SipClient::sendResponse(
    const std::string& message,
    int statusCode,
    const std::string& reasonPhrase)
{
    const std::string via = getHeader(message, "Via");
    const std::string from = getHeader(message, "From");
    const std::string to = getHeader(message, "To");
    const std::string callId = getHeader(message, "Call-ID");
    const std::string cseq = getHeader(message, "CSeq");

    std::string response;

    response +=
        "SIP/2.0 "
        + std::to_string(statusCode)
        + " "
        + reasonPhrase
        + "\r\n";

    response += "Via: " + via + "\r\n";
    response += "From: " + from + "\r\n";
    response += "To: " + to + "\r\n";
    response += "Call-ID: " + callId + "\r\n";
    response += "CSeq: " + cseq + "\r\n";
    response += "Content-Length: 0\r\n";
    response += "\r\n";

    if (!connection.send(
            response,
            connection.getFritzBoxIp(),
            connection.getSipPort()))
    {
        std::cerr << "Failed to send SIP response.\n";
    }
}

// ------------------------------------------------------------
// Refresh an existing SIP registration
// ------------------------------------------------------------

SipRegistrationResult SipClient::refreshRegistration()
{
    // Request a fresh Digest challenge for every refresh.
    int expectedCSeq = cseq;

    if (!sendRegister(false))
        return SipRegistrationResult::NetworkError;

    ReceiveResult result = receiveRegisterResponse(expectedCSeq);

    if (result.status != ReceiveStatus::Message)
        return SipRegistrationResult::NetworkError;

    if (result.message.rfind("SIP/2.0 401 ", 0) != 0)
    {
        std::cerr << "Expected a fresh SIP Digest challenge.\n";
        return result.message.rfind("SIP/2.0 403 ", 0) == 0 ||
               result.message.rfind("SIP/2.0 404 ", 0) == 0
            ? SipRegistrationResult::Rejected : SipRegistrationResult::ProtocolError;
    }

    const std::string authenticate =
        getHeader(result.message, "WWW-Authenticate");

    const std::string realm =
        getDigestParameter(authenticate, "realm");

    const std::string nonce =
        getDigestParameter(authenticate, "nonce");

    if (realm.empty() || nonce.empty())
    {
        std::cerr << "Invalid Digest challenge during refresh.\n";
        return SipRegistrationResult::ProtocolError;
    }

    digestRealm = realm;
    digestNonce = nonce;

    // Retry with the new challenge.
    expectedCSeq = cseq;

    if (!sendRegister(true, digestRealm, digestNonce))
        return SipRegistrationResult::NetworkError;

    result = receiveRegisterResponse(expectedCSeq);

    if (result.status != ReceiveStatus::Message)
        return SipRegistrationResult::NetworkError;

    if (result.message.rfind("SIP/2.0 200 ", 0) == 0)
        return SipRegistrationResult::Success;

    if (result.message.rfind("SIP/2.0 401 ", 0) == 0 &&
        staleChallenge(getHeader(result.message, "WWW-Authenticate")))
        return SipRegistrationResult::NetworkError;

    std::cerr << "Authenticated SIP registration refresh rejected.\n";

    return result.message.rfind("SIP/2.0 401 ", 0) == 0 ||
           result.message.rfind("SIP/2.0 403 ", 0) == 0 ||
           result.message.rfind("SIP/2.0 404 ", 0) == 0
        ? SipRegistrationResult::Rejected : SipRegistrationResult::ProtocolError;
}

// ------------------------------------------------------------
// Keep the local firewall's UDP state alive
//
// Stateful firewalls (for example ufw on Linux Mint) only accept the
// FRITZ!Box's INVITE as a reply while they remember our last packet to
// it. Linux forgets a short UDP exchange such as a REGISTER after about
// 30 seconds, so without traffic in between, calls are dropped for most
// of each registration interval. A tiny CRLF datagram, as sent by common
// SIP stacks, refreshes that state and is ignored by the FRITZ!Box.
// ------------------------------------------------------------

bool SipClient::sendKeepAlive()
{
    return connection.send(
        "\r\n\r\n",
        connection.getFritzBoxIp(),
        connection.getSipPort());
}

// ------------------------------------------------------------
// Main SIP loop
// ------------------------------------------------------------

SipRegistrationResult SipClient::run(const std::function<bool()>& continueMonitoring,
                                     std::chrono::milliseconds renewalDelay,
                                     std::chrono::milliseconds keepAliveInterval)
{
    using Clock = std::chrono::steady_clock;

    auto nextRegistration = Clock::now() + renewalDelay;
    auto nextKeepAlive = Clock::now() + keepAliveInterval;

    while (running)
    {
        if (continueMonitoring && !continueMonitoring())
            return SipRegistrationResult::NetworkError;

        if (Clock::now() >= nextRegistration)
        {
            const auto result = refreshRegistration();

            if (result == SipRegistrationResult::Success)
            {
                nextRegistration = Clock::now() + renewalDelay;
                nextKeepAlive = Clock::now() + keepAliveInterval;
            }
            else
            {
                std::cerr << "SIP registration refresh failed.\n";
                return result;
            }

            continue;
        }

        if (keepAliveInterval.count() > 0 && Clock::now() >= nextKeepAlive)
        {
            // A failed send is not fatal; the next refresh reports real errors.
            if (!sendKeepAlive())
                std::cerr << "Failed to send SIP keep-alive.\n";
            nextKeepAlive = Clock::now() + keepAliveInterval;
        }

        const ReceiveResult result = connection.receive(&running);

        if (result.status == ReceiveStatus::Timeout)
            continue;

        if (result.status == ReceiveStatus::Error)
        {
            if (running)
                std::cerr << "Socket receive error. Stopping monitor.\n";

            return SipRegistrationResult::NetworkError;
        }
        // Only the FRITZ!Box may announce calls.
        if (result.senderIp == connection.getFritzBoxIp())
            handleMessage(result.message);
    }
    return SipRegistrationResult::Success;
}

// ------------------------------------------------------------
// Stop monitoring
// ------------------------------------------------------------

void SipClient::stop()
{
    running = false;
}

// ------------------------------------------------------------
// Incoming-call callback
// ------------------------------------------------------------

void SipClient::setIncomingCallCallback(
    std::function<void(const CallInfo&)> callback)
{
    incomingCallCallback = std::move(callback);
}

// ------------------------------------------------------------
// Parse call information
// ------------------------------------------------------------

CallInfo SipClient::parseCallInfo(const std::string& message)
{
    CallInfo call;

    const std::string from = getHeader(message, "From");

    // Extract the caller identifier from the SIP URI.
    const auto sipStart = from.find("sip:");

    if (sipStart != std::string::npos)
    {
        const auto bracket = from.find('<');
        if (bracket != std::string::npos && bracket > 0 && bracket < sipStart)
        {
            const auto first = from.find_first_not_of(" \t");
            const auto last = from.find_last_not_of(" \t", bracket - 1);
            if (first != std::string::npos && last != std::string::npos && first <= last)
            {
                call.displayName = from.substr(first, last - first + 1);
                if (call.displayName.size() >= 2 &&
                    call.displayName.front() == '"' && call.displayName.back() == '"')
                    call.displayName = call.displayName.substr(1, call.displayName.size() - 2);
            }
        }
        const auto numberStart = sipStart + 4;
        const auto numberEnd = from.find('@', numberStart);

        if (numberEnd != std::string::npos)
            call.caller = from.substr(
                numberStart, numberEnd - numberStart);
        else
            call.caller = from.substr(numberStart);
    }
    else
    {
        call.caller = from;
    }

    // A withheld number arrives as "anonymous" (RFC 3323).
    if (isAnonymous(call.caller))
        call.caller.clear();
    if (isAnonymous(call.displayName))
        call.displayName.clear();

    call.calledParty = getHeader(message, "P-Called-Party-ID");
    call.callId = getHeader(message, "Call-ID");

    return call;
}

// ------------------------------------------------------------
// Receive the response for a specific REGISTER transaction
// ------------------------------------------------------------

ReceiveResult SipClient::receiveRegisterResponse(int expectedCSeq)
{
    const std::string expectedCSeqHeader =
        std::to_string(expectedCSeq) + " REGISTER";

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (running && std::chrono::steady_clock::now() < deadline)
    {
        const ReceiveResult result = connection.receive(&running);

        if (result.status != ReceiveStatus::Message)
            return result;

        const std::string& message = result.message;

        if (result.senderIp != connection.getFritzBoxIp() ||
            result.senderPort != connection.getSipPort())
            continue;

        // Keep handling calls while waiting for registration responses.
        if (message.rfind("INVITE ", 0) == 0 ||
            message.rfind("CANCEL ", 0) == 0)
        {
            handleMessage(message);
            continue;
        }

        // Return only the SIP response belonging to this transaction.
        if (message.rfind("SIP/2.0 ", 0) == 0 &&
            getHeader(message, "CSeq") == expectedCSeqHeader &&
            getHeader(message, "Call-ID") == callId)
        {
            if (message.size() >= 11 && message[8] == '1')
                continue;
            return result;
        }

        // Ignore unrelated messages without dumping their entire contents.
    }
    return { ReceiveStatus::Timeout, {} };
}
