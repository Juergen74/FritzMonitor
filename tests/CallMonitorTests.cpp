#include "CallMonitor.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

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

using Kind = CallMonitor::Kind;
using State = CallMonitor::CallState;

void testParse()
{
    auto call = CallMonitor::parseLine("21.12.26 13:22:48;CALL;0;11;0301234567;01713920012;SIP0;\r\n");
    expect(call && call->kind == Kind::Call && call->connectionId == "0" && call->number == "01713920012",
           "CALL parsed");
    auto connect = CallMonitor::parseLine("21.12.26 13:22:55;CONNECT;0;11;01713920012;");
    expect(connect && connect->kind == Kind::Connect && connect->number == "01713920012", "CONNECT parsed");
    auto disconnect = CallMonitor::parseLine("21.12.26 13:23:40;DISCONNECT;0;45;");
    expect(disconnect && disconnect->kind == Kind::Disconnect && disconnect->connectionId == "0",
           "DISCONNECT parsed");
    auto ring = CallMonitor::parseLine("21.12.26 13:30:00;RING;1;0301234567;5550123;SIP0;");
    expect(ring && ring->kind == Kind::Ring && ring->number == "0301234567", "RING parsed");
    expect(!CallMonitor::parseLine(""), "empty line ignored");
    expect(!CallMonitor::parseLine("hello"), "garbage ignored");
    expect(!CallMonitor::parseLine("21.12.26 13:30:00;FOO;1;2;"), "unknown type ignored");
    expect(!CallMonitor::parseLine("21.12.26 13:30:00;CALL;;11;0301234567;01713920012;"), "empty id ignored");
}

void feed(CallMonitor::Tracker& tracker, const char* line)
{
    if (const auto event = CallMonitor::parseLine(line))
        tracker.feed(*event);
}

void testTracker()
{
    {
        CallMonitor::Tracker tracker("01713920012");
        feed(tracker, "x;RING;3;01713920012;5550123;SIP0;");
        feed(tracker, "x;CALL;2;12;0301234567;03099999999;SIP0;");
        feed(tracker, "x;CONNECT;2;12;03099999999;");
        expect(tracker.state() == State::Waiting, "another call does not count");
        feed(tracker, "x;CALL;0;11;0301234567;01713920012;SIP0;");
        expect(tracker.state() == State::Waiting, "CALL alone is still waiting");
        feed(tracker, "x;CONNECT;0;11;01713920012;");
        expect(tracker.state() == State::Answered, "CONNECT answers");
        feed(tracker, "x;DISCONNECT;2;10;");
        expect(tracker.state() == State::Answered, "other call ending does not count");
        feed(tracker, "x;DISCONNECT;0;45;");
        expect(tracker.state() == State::Ended, "DISCONNECT ends");
    }
    {
        // Logged in another form: +49 instead of 0.
        CallMonitor::Tracker tracker("+491713920012");
        feed(tracker, "x;CALL;4;11;0301234567;01713920012;SIP0;");
        feed(tracker, "x;CONNECT;4;11;01713920012;");
        expect(tracker.state() == State::Answered, "+49 matches 0");
    }
    {
        // A local number logged with the area code.
        CallMonitor::Tracker tracker("5550123");
        feed(tracker, "x;CALL;5;11;0301234567;0305550123;SIP0;");
        feed(tracker, "x;DISCONNECT;5;0;");
        expect(tracker.state() == State::Ended, "not answered, ended");
    }
    {
        CallMonitor::Tracker tracker("0123");
        feed(tracker, "x;CALL;6;11;0301234567;0309990123;SIP0;");
        feed(tracker, "x;CONNECT;6;11;0309990123;");
        expect(tracker.state() == State::Waiting, "short suffix does not match");
    }
}

// A fake box: accepts one connection on a free port and sends lines.
struct FakeBox
{
    int listener = -1;
    int port = 0;
    std::thread thread;

    explicit FakeBox(std::vector<std::string> lines, std::chrono::milliseconds gap)
    {
        listener = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address));
        listen(listener, 1);
        socklen_t size = sizeof(address);
        getsockname(listener, reinterpret_cast<sockaddr*>(&address), &size);
        port = ntohs(address.sin_port);
        thread = std::thread([this, lines = std::move(lines), gap] {
            const int client = accept(listener, nullptr, nullptr);
            if (client < 0)
                return;
            for (const auto& line : lines)
            {
                std::this_thread::sleep_for(gap);
                send(client, line.data(), line.size(), 0);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            close(client);
        });
    }

    ~FakeBox()
    {
        thread.join();
        close(listener);
    }
};

void testWatch()
{
    {
        FakeBox box({"x;CALL;0;11;0301234567;01713920012;SIP0;\r\n", "x;CONNECT;0;11;015170",
                     "028950;\r\n", "x;DISCONNECT;0;45;\r\n"},
                    std::chrono::milliseconds(50));
        CallMonitor monitor("127.0.0.1", box.port);
        expect(monitor.connect(), "connects to the fake box");
        std::vector<State> seen;
        monitor.watch(std::stop_token{}, "01713920012", [&](State state) { seen.push_back(state); });
        expect(seen == std::vector<State>{State::Answered, State::Ended}, "watch reports answered, then ended");
        expect(!monitor.isConnected(), "closed after the call ended");
    }
    {
        // Stop requested while waiting.
        FakeBox box({"x;CALL;0;11;0301234567;01713920012;SIP0;\r\n"}, std::chrono::milliseconds(10));
        CallMonitor monitor("127.0.0.1", box.port);
        expect(monitor.connect(), "connects again");
        std::stop_source stop;
        std::thread stopper([&] {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            stop.request_stop();
        });
        const auto start = std::chrono::steady_clock::now();
        monitor.watch(stop.get_token(), "01713920012", [](State) {});
        stopper.join();
        expect(std::chrono::steady_clock::now() - start < std::chrono::seconds(2), "stop ends watch quickly");
    }
    {
        // Nothing listens: the call monitor is off.
        const int probe = socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bind(probe, reinterpret_cast<sockaddr*>(&address), sizeof(address));
        socklen_t size = sizeof(address);
        getsockname(probe, reinterpret_cast<sockaddr*>(&address), &size);
        const int freePort = ntohs(address.sin_port);
        close(probe);
        CallMonitor monitor("127.0.0.1", freePort);
        expect(!monitor.connect(), "a closed port means the call monitor is off");
    }
}
}

int main()
{
    testParse();
    testTracker();
    testWatch();
    if (success)
        std::cout << "Call monitor tests passed\n";
    return success ? 0 : 1;
}
