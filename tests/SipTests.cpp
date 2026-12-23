#include "CallInfo.h"
#include "FritzBoxConnection.h"
#include "SipClient.h"

#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>

#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace
{
std::string header(const std::string& message, const std::string& name)
{
    const auto start = message.find("\r\n" + name + ": ");
    if (start == std::string::npos)
        return {};
    const auto value = start + name.size() + 4;
    return message.substr(value, message.find("\r\n", value) - value);
}

bool registrationTest(const std::string& firstStatus, const std::string& challenge,
                      const std::string& secondStatus, SipRegistrationResult expected,
                      bool sendUnrelated = false, bool sendInvite = false,
                      const std::string& secondChallenge = {},
                      const std::string& refreshResult = {})
{
    const int server = socket(AF_INET, SOCK_DGRAM, 0);
    if (server < 0)
        return false;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = 0;
    if (bind(server, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0)
    {
        close(server);
        return false;
    }
    socklen_t addressSize = sizeof(address);
    if (getsockname(server, reinterpret_cast<sockaddr*>(&address), &addressSize) < 0)
    {
        close(server);
        return false;
    }
    timeval timeout{5, 0};
    setsockopt(server, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    const int port = ntohs(address.sin_port);
    bool served = true;
    std::thread responder([&] {
        const auto respond = [&](const std::string& status, const std::string& extra) {
            char buffer[8192];
            sockaddr_in peer{};
            socklen_t peerSize = sizeof(peer);
            ssize_t length;
            do
            {
                length = recvfrom(server, buffer, sizeof(buffer), 0,
                                  reinterpret_cast<sockaddr*>(&peer), &peerSize);
            } while (length > 0 && std::string_view(buffer, length).starts_with("SIP/2.0 "));
            if (length <= 0)
                return false;
            const std::string request(buffer, length);
            const auto cseq = header(request, "CSeq");
            const auto callId = header(request, "Call-ID");
            if (cseq.empty() || callId.empty())
                return false;
            const std::string response = "SIP/2.0 " + status + "\r\nCSeq: " + cseq +
                "\r\nCall-ID: " + callId + "\r\n" + extra + "\r\n";
            if (sendUnrelated)
            {
                const std::string unrelated =
                    "SIP/2.0 403 Forbidden\r\nCSeq: 999 REGISTER\r\nCall-ID: " +
                    callId + "\r\n\r\n";
                if (sendto(server, unrelated.data(), unrelated.size(), 0,
                           reinterpret_cast<sockaddr*>(&peer), peerSize) !=
                    static_cast<ssize_t>(unrelated.size()))
                    return false;
                const std::string wrongCall =
                    "SIP/2.0 403 Forbidden\r\nCSeq: " + cseq +
                    "\r\nCall-ID: unrelated-call\r\n\r\n";
                if (sendto(server, wrongCall.data(), wrongCall.size(), 0,
                           reinterpret_cast<sockaddr*>(&peer), peerSize) !=
                    static_cast<ssize_t>(wrongCall.size()))
                    return false;
                const int other = socket(AF_INET, SOCK_DGRAM, 0);
                if (other < 0)
                    return false;
                const std::string spoof =
                    "SIP/2.0 403 Forbidden\r\nCSeq: " + cseq +
                    "\r\nCall-ID: " + callId + "\r\n\r\n";
                const auto sent = sendto(other, spoof.data(), spoof.size(), 0,
                                         reinterpret_cast<sockaddr*>(&peer), peerSize);
                close(other);
                if (sent != static_cast<ssize_t>(spoof.size()))
                    return false;
            }
            if (sendInvite)
            {
                const std::string invite =
                    "INVITE sip:test@localhost SIP/2.0\r\n"
                    "From: \"Test Caller\" <sip:0305550123@localhost>\r\n"
                    "Call-ID: invite-test\r\nCSeq: 1 INVITE\r\n\r\n";
                if (sendto(server, invite.data(), invite.size(), 0,
                           reinterpret_cast<sockaddr*>(&peer), peerSize) !=
                    static_cast<ssize_t>(invite.size()))
                    return false;
            }
            if (status.empty())
                return true;
            return sendto(server, response.data(), response.size(), 0,
                          reinterpret_cast<sockaddr*>(&peer), peerSize) ==
                static_cast<ssize_t>(response.size());
        };
        served = respond(firstStatus, challenge);
        if (served && !secondStatus.empty())
            served = respond(secondStatus, secondChallenge);
        if (served && !refreshResult.empty())
            served = respond("401 Unauthorized", challenge) &&
                     respond(refreshResult, {});
    });

    FritzBoxConnection connection("localhost", "127.0.0.1", port, 0);
    SipClient client(connection);
    CallInfo receivedCall;
    client.setIncomingCallCallback([&](const CallInfo& call) { receivedCall = call; });
    auto result = connection.open()
        ? client.registerUser("test-user", "test-password")
        : SipRegistrationResult::NetworkError;
    if (result == SipRegistrationResult::Success && !refreshResult.empty())
        result = client.run({}, std::chrono::milliseconds(0));
    responder.join();
    close(server);
    if (!served || result != expected ||
        (sendInvite && (receivedCall.caller != "0305550123" ||
                        receivedCall.displayName != "Test Caller")))
    {
        std::cerr << "Unexpected result for SIP " << firstStatus
                  << " / " << secondStatus << '\n';
        return false;
    }
    return true;
}

bool keepAliveTest()
{
    const int server = socket(AF_INET, SOCK_DGRAM, 0);
    if (server < 0)
        return false;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(server, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0)
    {
        close(server);
        return false;
    }
    socklen_t addressSize = sizeof(address);
    if (getsockname(server, reinterpret_cast<sockaddr*>(&address), &addressSize) < 0)
    {
        close(server);
        return false;
    }
    timeval timeout{5, 0};
    setsockopt(server, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));

    FritzBoxConnection connection("localhost", "127.0.0.1", ntohs(address.sin_port), 0);
    SipClient client(connection);
    bool keepAliveReceived = false;
    bool keepAliveFromClientPort = false;
    std::thread responder([&] {
        const char* statuses[] = {
            "401 Unauthorized\r\nWWW-Authenticate: Digest realm=\"test\", nonce=\"test\"",
            "200 OK"};
        for (const char* status : statuses)
        {
            char buffer[8192];
            sockaddr_in peer{};
            socklen_t peerSize = sizeof(peer);
            const auto length = recvfrom(server, buffer, sizeof(buffer), 0,
                                         reinterpret_cast<sockaddr*>(&peer), &peerSize);
            if (length <= 0)
                return;
            const std::string request(buffer, length);
            const std::string response = std::string("SIP/2.0 ") + status +
                "\r\nCSeq: " + header(request, "CSeq") +
                "\r\nCall-ID: " + header(request, "Call-ID") + "\r\n\r\n";
            sendto(server, response.data(), response.size(), 0,
                   reinterpret_cast<sockaddr*>(&peer), peerSize);
        }
        char buffer[64];
        sockaddr_in peer{};
        socklen_t peerSize = sizeof(peer);
        const auto length = recvfrom(server, buffer, sizeof(buffer), 0,
                                     reinterpret_cast<sockaddr*>(&peer), &peerSize);
        keepAliveReceived = length > 0 && std::string(buffer, length) == "\r\n\r\n";
        keepAliveFromClientPort = ntohs(peer.sin_port) == connection.getLocalPort();
        client.stop();
    });

    auto result = connection.open()
        ? client.registerUser("test-user", "test-password")
        : SipRegistrationResult::NetworkError;
    if (result == SipRegistrationResult::Success)
        result = client.run({}, std::chrono::hours(1), std::chrono::milliseconds(50));
    else
        client.stop();
    responder.join();
    close(server);
    if (result != SipRegistrationResult::Success || !keepAliveReceived ||
        !keepAliveFromClientPort)
    {
        std::cerr << "SIP keep-alive was not sent from the SIP port\n";
        return false;
    }
    return true;
}

// While listening: a repeated INVITE is one call, a withheld number is empty,
// and an INVITE from another address than the box's is ignored.
bool incomingCallsTest()
{
    const auto bound = [](const char* ip, sockaddr_in& address) {
        const int fd = socket(AF_INET, SOCK_DGRAM, 0);
        address = {};
        address.sin_family = AF_INET;
        inet_pton(AF_INET, ip, &address.sin_addr);
        socklen_t size = sizeof(address);
        if (bind(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0 ||
            getsockname(fd, reinterpret_cast<sockaddr*>(&address), &size) < 0)
        {
            close(fd);
            return -1;
        }
        return fd;
    };
    sockaddr_in address{};
    const int server = bound("127.0.0.1", address);
    if (server < 0)
        return false;
    timeval timeout{3, 0};
    setsockopt(server, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));

    FritzBoxConnection connection("localhost", "127.0.0.1", ntohs(address.sin_port), 0);
    if (!connection.open())
    {
        close(server);
        return false;
    }
    sockaddr_in client{};
    client.sin_family = AF_INET;
    client.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    client.sin_port = htons(connection.getLocalPort());
    const auto invite = [&](int fd, const std::string& from, const std::string& callId) {
        const std::string message = "INVITE sip:test@localhost SIP/2.0\r\nFrom: " + from +
            "\r\nCall-ID: " + callId + "\r\nCSeq: 1 INVITE\r\n\r\n";
        sendto(fd, message.data(), message.size(), 0,
               reinterpret_cast<sockaddr*>(&client), sizeof(client));
    };

    // Only Linux answers on all of 127.0.0.0/8 without further setup.
    sockaddr_in otherAddress{};
    if (const int other = bound("127.0.0.2", otherAddress); other >= 0)
    {
        invite(other, "<sip:0305550199@localhost>", "other");
        close(other);
    }
    invite(server, "<sip:0305550123@localhost>", "first");
    invite(server, "<sip:0305550123@localhost>", "first");
    invite(server, "\"Anonymous\" <sip:anonymous@anonymous.invalid>", "second");

    std::vector<CallInfo> calls;
    SipClient sip(connection);
    sip.setIncomingCallCallback([&](const CallInfo& call) {
        calls.push_back(call);
        if (calls.size() == 2)
            sip.stop();
    });
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    sip.run([&] { return std::chrono::steady_clock::now() < deadline; });

    int answers = 0;
    char buffer[1024];
    for (; answers < 3 && recv(server, buffer, sizeof(buffer), 0) > 0; ++answers)
        if (!std::string_view(buffer).starts_with("SIP/2.0 100 "))
            break;
    close(server);
    if (calls.size() != 2 || calls[0].caller != "0305550123" || !calls[1].caller.empty() ||
        !calls[1].displayName.empty() || answers != 3)
    {
        std::cerr << "Unexpected incoming calls while listening\n";
        return false;
    }
    return true;
}

bool stopDuringRegistrationTest()
{
    const int server = socket(AF_INET, SOCK_DGRAM, 0);
    if (server < 0)
        return false;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(server, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0)
    {
        close(server);
        return false;
    }
    socklen_t addressSize = sizeof(address);
    if (getsockname(server, reinterpret_cast<sockaddr*>(&address), &addressSize) < 0)
    {
        close(server);
        return false;
    }
    timeval timeout{3, 0};
    setsockopt(server, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    FritzBoxConnection connection("localhost", "127.0.0.1", ntohs(address.sin_port), 0);
    if (!connection.open())
    {
        close(server);
        return false;
    }
    SipClient client(connection);
    std::thread worker([&] { client.registerUser("test-user", "test-password"); });
    char buffer[8192];
    const auto received = recv(server, buffer, sizeof(buffer), 0);
    const auto start = std::chrono::steady_clock::now();
    client.stop();
    worker.join();
    const auto elapsed = std::chrono::steady_clock::now() - start;
    close(server);
    if (received <= 0 || elapsed > std::chrono::seconds(2))
    {
        std::cerr << "SIP registration did not stop promptly\n";
        return false;
    }
    return true;
}
}

int main()
{
    const std::string validChallenge =
        "WWW-Authenticate: Digest realm=\"test\", nonce=\"test\"\r\n";
    bool ok = true;
    ok &= registrationTest("403 Forbidden", "", "", SipRegistrationResult::Rejected);
    ok &= registrationTest("401 Unauthorized", validChallenge, "403 Forbidden",
                           SipRegistrationResult::Rejected);
    ok &= registrationTest("401 Unauthorized", validChallenge, "401 Unauthorized",
                           SipRegistrationResult::NetworkError, false, false,
                           "WWW-Authenticate: Digest stale=true\r\n");
    ok &= registrationTest("401 Unauthorized", validChallenge, "200 OK",
                           SipRegistrationResult::Success, true, true);
    ok &= registrationTest("401 Unauthorized", validChallenge, "200 OK",
                           SipRegistrationResult::Rejected, false, false, "",
                           "403 Forbidden");
    ok &= registrationTest("401 Unauthorized", "", "", SipRegistrationResult::ProtocolError);
    ok &= registrationTest("500 Server Error", "", "", SipRegistrationResult::ProtocolError);
    ok &= registrationTest("", "", "", SipRegistrationResult::ChallengeTimeout);
    ok &= keepAliveTest();
    ok &= incomingCallsTest();
    ok &= stopDuringRegistrationTest();
    return ok ? 0 : 1;
}
