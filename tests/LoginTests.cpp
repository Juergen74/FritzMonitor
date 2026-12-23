#include "FritzBoxSetup.h"

#include <arpa/inet.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <iostream>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>

namespace
{
using namespace std::chrono_literals;

std::string httpResponse(const std::string& body)
{
    return "HTTP/1.1 200 OK\r\nContent-Length: " + std::to_string(body.size()) +
           "\r\nConnection: close\r\n\r\n" + body;
}

bool check(const std::string& response, const std::optional<std::string>& expected,
           bool stall = false, bool cancel = false)
{
    const int server = socket(AF_INET, SOCK_STREAM, 0);
    if (server < 0)
        return false;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(server, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0 ||
        listen(server, 1) < 0)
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
    bool receivedRequest = false;
    std::thread responder([&] {
        const int client = accept(server, nullptr, nullptr);
        if (client < 0)
            return;
        char buffer[1024];
        const auto count = recv(client, buffer, sizeof(buffer), 0);
        receivedRequest = count > 0 &&
            std::string_view(buffer, count).find("GET /login_sid.lua?version=2 ") == 0;
        if (stall)
            std::this_thread::sleep_for(400ms);
        else if (count > 0)
            send(client, response.data(), response.size(), 0);
        close(client);
    });

    std::stop_source stop;
    std::jthread canceller;
    if (cancel)
        canceller = std::jthread([&] {
            std::this_thread::sleep_for(100ms);
            stop.request_stop();
        });
    const auto start = std::chrono::steady_clock::now();
    const auto actual = FritzBoxSetup::getDefaultUsername(
        "127.0.0.1", ntohs(address.sin_port), stop.get_token(), stall && !cancel ? 120ms : 2s);
    const auto elapsed = std::chrono::steady_clock::now() - start;
    responder.join();
    close(server);
    return receivedRequest && actual == expected &&
           (!stall || elapsed < 350ms);
}
}

int main()
{
    const std::string prefix =
        "<?xml version=\"1.0\"?><SessionInfo><SID>0000000000000000</SID>"
        "<Challenge>abcd</Challenge>";
    const std::string suffix = "</SessionInfo>";
    if (!check(httpResponse(prefix + "<Users><User last=\"0\">other</User>"
                            "<User last=\"1\">Alice &amp; Bob</User></Users>" + suffix),
               std::string("Alice & Bob")) ||
        !check(httpResponse(prefix + "<Users><User last=\"0\">other</User></Users>" + suffix),
               std::string{}) ||
        !check("HTTP/1.0 200 OK\r\nConnection: close\r\n\r\n" + prefix + suffix,
               std::string{}) ||
        !check("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\n\r\n", std::nullopt) ||
        !check(httpResponse("<SessionInfo/>"), std::nullopt) ||
        !check(httpResponse(prefix), std::nullopt) ||
        !check("HTTP/1.1 200 OK\r\nContent-Length: 999\r\n\r\n" + prefix + suffix,
               std::nullopt) ||
        !check("HTTP/1.1 200 OK\r\nContent-Length: 12invalid\r\n\r\n" + prefix + suffix,
               std::nullopt) ||
        !check({}, std::nullopt, true) ||
        !check({}, std::nullopt, true, true))
    {
        std::cerr << "FRITZ!Box login request test failed\n";
        return 1;
    }
    if (FritzBoxSetup::getDefaultUsername("127.0.0.1", 0, {}, 200ms))
    {
        std::cerr << "Unreachable FRITZ!Box login unexpectedly succeeded\n";
        return 1;
    }
    return 0;
}
