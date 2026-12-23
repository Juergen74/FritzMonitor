#pragma once

// A FRITZ!Box stand-in for the TR-064 tests, speaking HTTP Digest and SOAP
// like the real one.

#include "Utils.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

struct Request
{
    std::string path;
    std::string action;  // From the SOAPAction header, after '#'.
    std::string service; // From the SOAPAction header, before '#'.
    std::string body;
};

inline std::string soapOk(const std::string& service, const std::string& action, const std::string& inner = {})
{
    const std::string body =
        "<?xml version=\"1.0\"?><s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\">"
        "<s:Body><u:" + action + "Response xmlns:u=\"" + service + "\">" + inner +
        "</u:" + action + "Response></s:Body></s:Envelope>";
    return "HTTP/1.1 200 OK\r\nContent-Type: text/xml\r\nContent-Length: " +
           std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
}

inline std::string soapFault(int code, const std::string& description)
{
    const std::string body =
        "<?xml version=\"1.0\"?><s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\">"
        "<s:Body><s:Fault><faultcode>s:Client</faultcode><faultstring>UPnPError</faultstring>"
        "<detail><UPnPError xmlns=\"urn:schemas-upnp-org:control-1-0\">"
        "<errorCode>" + std::to_string(code) + "</errorCode>"
        "<errorDescription>" + description + "</errorDescription>"
        "</UPnPError></detail></s:Fault></s:Body></s:Envelope>";
    return "HTTP/1.1 500 Internal Server Error\r\nContent-Type: text/xml\r\nContent-Length: " +
           std::to_string(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
}

inline std::string digestParameter(std::string_view header, const std::string& key)
{
    const std::string needle = key + "=";
    std::size_t position = 0;
    while ((position = header.find(needle, position)) != std::string_view::npos)
    {
        if (position == 0 || header[position - 1] == ' ' || header[position - 1] == ',')
            break;
        position += needle.size();
    }
    if (position == std::string_view::npos)
        return {};
    auto start = position + needle.size();
    if (start < header.size() && header[start] == '"')
    {
        const auto end = header.find('"', start + 1);
        return std::string(header.substr(start + 1, end - start - 1));
    }
    const auto end = header.find(',', start);
    return std::string(header.substr(start, end == std::string_view::npos ? std::string_view::npos : end - start));
}

// A FRITZ!Box stand-in on 127.0.0.1: asks for Digest authentication like the
// box, records each authenticated action and answers through the handler.
class FakeBox
{
public:
    std::string user = "dialer";
    std::string password = "s3cret & more";
    std::function<std::string(const Request&)> handler;

    FakeBox()
    {
        server = socket(AF_INET, SOCK_STREAM, 0);
        const int reuse = 1;
        setsockopt(server, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        bind(server, reinterpret_cast<sockaddr*>(&address), sizeof(address));
        listen(server, 8);
        socklen_t size = sizeof(address);
        getsockname(server, reinterpret_cast<sockaddr*>(&address), &size);
        port = ntohs(address.sin_port);
        thread = std::thread([this] { run(); });
    }

    ~FakeBox()
    {
        stopping = true;
        thread.join();
        close(server);
    }

    unsigned short getPort() const { return port; }

    std::vector<Request> requests()
    {
        std::lock_guard lock(mutex);
        return recorded;
    }

    std::vector<std::string> actions()
    {
        std::vector<std::string> names;
        for (const auto& request : requests())
            names.push_back(request.action);
        return names;
    }

private:
    void run()
    {
        while (!stopping)
        {
            pollfd descriptor{server, POLLIN, 0};
            if (poll(&descriptor, 1, 20) <= 0)
                continue;
            const int client = accept(server, nullptr, nullptr);
            if (client < 0)
                continue;
            serve(client);
            close(client);
        }
    }

    void serve(int client)
    {
        std::string data;
        char buffer[4096];
        std::size_t headerEnd = std::string::npos;
        std::size_t length = 0;
        while (true)
        {
            const auto count = recv(client, buffer, sizeof(buffer), 0);
            if (count <= 0)
                return;
            data.append(buffer, static_cast<std::size_t>(count));
            if (headerEnd == std::string::npos && (headerEnd = data.find("\r\n\r\n")) != std::string::npos)
            {
                const auto header = data.find("Content-Length: ");
                if (header != std::string::npos)
                    length = std::stoul(data.substr(header + 16));
            }
            if (headerEnd != std::string::npos && data.size() >= headerEnd + 4 + length)
                break;
        }

        const std::string headers = data.substr(0, headerEnd);
        Request request;
        request.body = data.substr(headerEnd + 4);
        request.path = headers.substr(5, headers.find(' ', 5) - 5);
        const auto soapAction = headers.find("SOAPAction: \"");
        if (soapAction != std::string::npos)
        {
            const auto start = soapAction + 13;
            const auto end = headers.find('"', start);
            const std::string value = headers.substr(start, end - start);
            request.service = value.substr(0, value.find('#'));
            request.action = value.substr(value.find('#') + 1);
        }

        std::string response;
        if (!authorized(headers, request.path))
        {
            response =
                "HTTP/1.1 401 Unauthorized\r\n"
                "WWW-Authenticate: Digest realm=\"F!Box SOAP-Auth\", nonce=\"9A2B3C4D\", algorithm=MD5, qop=\"auth\"\r\n"
                "Content-Length: 0\r\nConnection: close\r\n\r\n";
        }
        else
        {
            {
                std::lock_guard lock(mutex);
                recorded.push_back(request);
            }
            response = handler ? handler(request) : soapFault(401, "Invalid Action");
        }
        send(client, response.data(), response.size(), 0);
    }

    bool authorized(const std::string& headers, const std::string& path) const
    {
        const auto start = headers.find("Authorization: Digest ");
        if (start == std::string::npos)
            return false;
        const auto end = headers.find("\r\n", start);
        const std::string value = headers.substr(start + 22, end - start - 22);
        const auto ha1 = Utils::md5(digestParameter(value, "username") + ":F!Box SOAP-Auth:" + password);
        const auto ha2 = Utils::md5("POST:" + digestParameter(value, "uri"));
        const auto expected = Utils::md5(ha1 + ":9A2B3C4D:" + digestParameter(value, "nc") + ":" +
                                         digestParameter(value, "cnonce") + ":auth:" + ha2);
        return digestParameter(value, "username") == user && digestParameter(value, "uri") == path &&
               digestParameter(value, "response") == expected;
    }

    int server = -1;
    unsigned short port = 0;
    std::atomic<bool> stopping{false};
    std::thread thread;
    std::mutex mutex;
    std::vector<Request> recorded;
};
