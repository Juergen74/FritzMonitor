#include "FritzBoxSetup.h"
#include "FritzBoxConnection.h"
#include "Localization.h"
#include "Utils.h"
#include "pugixml.hpp"

#include <array>
#include <algorithm>
#include <charconv>
#include <cctype>
#include <cerrno>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <string_view>
#include <chrono>
#include <utility>

#include <arpa/inet.h>
#include <netdb.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

namespace
{
    constexpr char VOIP_CONTROL_URL[] = "/upnp/control/x_voip";
    constexpr char VOIP_SERVICE_TYPE[] = "urn:dslforum-org:service:X_VoIP:1";

    constexpr char PHONEBOOK_CONTROL_URL[] = "/upnp/control/x_contact";
    constexpr char PHONEBOOK_SERVICE_TYPE[] = "urn:dslforum-org:service:X_AVM-DE_OnTel:1";
    constexpr char PHONEBOOK_NAME[] = "FritzMonitor";

    // Only letters and digits: the box also allows "-._" in phone passwords.
    constexpr std::string_view PASSWORD_CHARACTERS =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";

    // A phone book named "FritzMonitor" that a user made has no such ExtraID.
    bool isPhonePassword(std::string_view text)
    {
        return text.size() == FritzBoxSetup::phonePasswordLength &&
               text.find_first_not_of(PASSWORD_CHARACTERS) == std::string_view::npos;
    }

    // Extract the body from a raw HTTP response.
    bool extractHttpBody(
        const std::string& response,
        std::string& body)
    {
        const auto bodyStart = response.find("\r\n\r\n");

        if (bodyStart == std::string::npos)
            return false;

        body = response.substr(bodyStart + 4);
        return true;
    }

    // Parse the SOAP response and extract the escaped client-list XML.
    bool extractClientList(
        const std::string& response,
        std::string& clientList)
    {
        if (response.find(" 200 ") == std::string::npos ||
            response.find("X_AVM-DE_GetClientsResponse") ==
                std::string::npos)
        {
            std::cerr << "Could not retrieve IP telephone list.\n";
            return false;
        }

        std::string body;

        if (!extractHttpBody(response, body))
        {
            std::cerr << "Invalid HTTP response.\n";
            return false;
        }

        pugi::xml_document soapDoc;

        const auto soapResult = soapDoc.load_string(body.c_str());

        if (!soapResult)
        {
            std::cerr << "Could not parse SOAP response: "
                      << soapResult.description() << '\n';
            return false;
        }

        const auto listNode = soapDoc.select_node(
            "//*[local-name()='NewX_AVM-DE_ClientList']");

        if (!listNode)
        {
            std::cerr << "Could not find IP telephone list.\n";
            return false;
        }

        clientList = listNode.node().text().as_string();

        return true;
    }
}

// ============================================================
// Constructor
// ============================================================

FritzBoxSetup::FritzBoxSetup(FritzBox& box, unsigned short tr064Port)
    : box(box),
      tr064Port(tr064Port),
      checkRegistration([this](const std::string& phonePassword) {
          FritzBoxConnection connection(this->box);
          if (!connection.open())
              return SipRegistrationResult::NetworkError;
          return SipClient(connection).registerUser(this->box.getSipUsername(), phonePassword);
      })
{
}

// ============================================================
// Callbacks
// ============================================================

void FritzBoxSetup::setStatusCallback(StatusCallback callback)
{
    statusCallback = std::move(callback);
}

void FritzBoxSetup::setPhonePasswordSaver(PasswordSaver saver)
{
    savePhonePassword = std::move(saver);
}

void FritzBoxSetup::setRegistrationCheck(RegistrationCheck check)
{
    checkRegistration = std::move(check);
}

void FritzBoxSetup::reportStatus(const std::string& message) const
{
    if (statusCallback)
        statusCallback(message);
}

// ============================================================
// Discover the last-used FRITZ!Box username
// ============================================================

std::optional<std::string> FritzBoxSetup::getDefaultUsername(std::stop_token stop)
{
    return getDefaultUsername(box.getIp(), 80, stop, std::chrono::seconds(2));
}

// ============================================================
// Initialization
// ============================================================

bool FritzBoxSetup::initialize(
    const std::string& username,
    const std::string& password)
{
    reportStatus(Localization::tr("Checking FRITZ!Box connection..."));

    if (!box.isDetected())
    {
        reportStatus(Localization::tr("No FRITZ!Box detected."));
        std::cerr << "No FRITZ!Box detected.\n";
        return false;
    }

    if (username.empty())
    {
        reportStatus(Localization::tr("Please enter your FRITZ!Box username."));
        std::cerr << "No FRITZ!Box username provided.\n";
        return false;
    }

    if (password.empty())
    {
        reportStatus(Localization::tr("Please enter your FRITZ!Box password."));
        std::cerr << "No FRITZ!Box password provided.\n";
        return false;
    }

    this->username = username;
    this->password = password;

    reportStatus(Localization::tr("Authenticating with the FRITZ!Box..."));

    const std::string response = soapRequest(
        VOIP_CONTROL_URL,
        VOIP_SERVICE_TYPE,
        "X_AVM-DE_GetNumberOfClients",
        "");

    if (response.find(" 200 OK") == std::string::npos ||
        response.find("X_AVM-DE_GetNumberOfClientsResponse") ==
            std::string::npos)
    {
        const auto answer = Tr064Client::parse(response);
        const char* reason = "The FRITZ!Box refused the request.";
        if (answer.httpStatus == 0)
            reason = "Could not reach the FRITZ!Box.";
        else if (answer.httpStatus == 401)
            reason = "Authentication failed. Check your username and password.";
        else if (answer.errorCode == 606)
            reason = "This FRITZ!Box user is not allowed to use the phone functions.";
        reportStatus(Localization::tr(reason));

        std::cerr << "Setup login failed: HTTP " << answer.httpStatus
                  << ", error " << answer.errorCode << ".\n";

        this->password.clear();
        return false;
    }

    std::cout << "Successfully authenticated with the FRITZ!Box!\n";

    reportStatus(Localization::tr("Authentication successful. Preparing FritzMonitor..."));

    if (!initializePhone())
    {
        // The step that failed has already reported why.
        this->password.clear();
        return false;
    }

    this->password.clear();

    reportStatus(Localization::tr("FritzMonitor setup completed successfully!"));
    return true;
}

// ============================================================
// Initialize the shared FritzMonitor phone
// ============================================================

bool FritzBoxSetup::initializePhone()
{
    reportStatus(Localization::tr("Checking for an existing FritzMonitor phone..."));

    int clientIndex = -1;

    if (!findMonitorPhone(clientIndex))
    {
        reportStatus(Localization::tr("Could not check existing FritzMonitor phones."));
        std::cerr << "Could not check existing FritzMonitor phones.\n";
        return false;
    }

    reportStatus(Localization::tr("Looking for the shared phone password on the FRITZ!Box..."));

    std::string phonePassword;
    if (!findSharedPassword(phonePassword))
    {
        reportStatus(Localization::tr("Could not read the FRITZ!Box phone books."));
        return false;
    }

    const bool newPassword = phonePassword.empty();
    if (newPassword && !storeSharedPassword(phonePassword))
    {
        reportStatus(Localization::tr("Could not store the shared phone password on the FRITZ!Box."));
        return false;
    }

    if (clientIndex < 0)
    {
        reportStatus(Localization::tr("No existing phone found. Preparing to create one."));
        std::cout << "FritzMonitor phone not found.\n";

        if (!createMonitorPhone(phonePassword))
            return false;
    }
    else
    {
        // An existing phone keeps its settings unless it has another password.
        bool replacePassword = newPassword;
        if (!replacePassword)
        {
            reportStatus(Localization::tr("Checking the phone password..."));
            replacePassword = checkRegistration(phonePassword) == SipRegistrationResult::Rejected;
        }

        if (replacePassword)
        {
            reportStatus(Localization::tr("Setting a new password for the FritzMonitor phone..."));
            if (!writeMonitorPhone(clientIndex, phonePassword))
                return false;
        }

        std::cout << "FritzMonitor phone is ready at index "
                  << clientIndex << ".\n";
    }

    if (!savePhonePassword || !savePhonePassword(phonePassword))
    {
        reportStatus(Localization::tr(
            "The phone is ready, but its password could not be saved in the system keyring. "
            "Unlock the keyring and run setup again."));
        std::cerr << "Could not save the phone password in the keyring.\n";
        return false;
    }
    return true;
}

// ============================================================
// Shared phone password
// ============================================================

std::string FritzBoxSetup::generatePhonePassword()
{
    std::random_device random;
    std::uniform_int_distribution<std::size_t> pick(0, PASSWORD_CHARACTERS.size() - 1);

    std::string result;
    for (std::size_t i = 0; i < phonePasswordLength; ++i)
        result += PASSWORD_CHARACTERS[pick(random)];
    return result;
}

bool FritzBoxSetup::findSharedPassword(std::string& phonePassword)
{
    constexpr int NO_SUCH_PHONEBOOK = 713;

    phonePassword.clear();

    auto tr064 = client();
    const auto list = tr064.call(
        PHONEBOOK_CONTROL_URL, PHONEBOOK_SERVICE_TYPE, "GetPhonebookList", "");

    if (!list.ok() || !list.has("NewPhonebookList"))
    {
        std::cerr << "Could not read the phone book list: error "
                  << list.errorCode << ".\n";
        return false;
    }

    // Comma-separated phone book IDs. The first match wins, so that all
    // computers agree if two of them ever added a phone book at once.
    std::istringstream ids(list.value("NewPhonebookList"));
    for (std::string id; std::getline(ids, id, ',');)
    {
        const auto book = tr064.call(
            PHONEBOOK_CONTROL_URL, PHONEBOOK_SERVICE_TYPE, "GetPhonebook",
            "<NewPhonebookID>" + Tr064Client::xmlEscape(id) + "</NewPhonebookID>");

        if (book.errorCode == NO_SUCH_PHONEBOOK)
            continue; // Deleted in the meantime.

        // Do not guess: treating an unreadable phone book as missing would
        // give the phone a new password and sign out the other computers.
        if (!book.ok())
        {
            std::cerr << "Could not read phone book " << id << ": error "
                      << book.errorCode << ".\n";
            return false;
        }

        const std::string extraId = book.value("NewPhonebookExtraID");
        if (book.value("NewPhonebookName") == PHONEBOOK_NAME && isPhonePassword(extraId))
        {
            phonePassword = extraId;
            return true;
        }
    }

    return true;
}

bool FritzBoxSetup::storeSharedPassword(std::string& phonePassword)
{
    const auto added = client().call(
        PHONEBOOK_CONTROL_URL, PHONEBOOK_SERVICE_TYPE, "AddPhonebook",
        "<NewPhonebookName>" + std::string(PHONEBOOK_NAME) + "</NewPhonebookName>"
        "<NewPhonebookExtraID>" + generatePhonePassword() + "</NewPhonebookExtraID>");

    if (!added.ok())
    {
        std::cerr << "Could not add the FritzMonitor phone book: error "
                  << added.errorCode << ".\n";
        return false;
    }

    // Use what the other computers will read.
    return findSharedPassword(phonePassword) && !phonePassword.empty();
}

// ============================================================
// HTTP GET request
// ============================================================

std::optional<std::string> FritzBoxSetup::getDefaultUsername(
    const std::string& ip, unsigned short port, std::stop_token stop,
    std::chrono::milliseconds timeout)
{
    using Clock = std::chrono::steady_clock;
    constexpr std::size_t maxResponseSize = 128 * 1024;
    const auto deadline = Clock::now() + timeout;
    sockaddr_in address{};
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    if (inet_pton(AF_INET, ip.c_str(), &address.sin_addr) != 1)
    {
        std::cerr << "Cannot check FRITZ!Box login: invalid router IP.\n";
        return std::nullopt;
    }

    const int socketFd = socket(AF_INET, SOCK_STREAM, 0);
    if (socketFd < 0)
    {
        perror("FRITZ!Box login socket");
        return std::nullopt;
    }

    struct SocketGuard
    {
        int fd;
        ~SocketGuard() { close(fd); }
    } guard{socketFd};

#ifdef SO_NOSIGPIPE
    const int noSigpipe = 1;
    if (setsockopt(socketFd, SOL_SOCKET, SO_NOSIGPIPE, &noSigpipe, sizeof(noSigpipe)) < 0)
    {
        perror("FRITZ!Box login SO_NOSIGPIPE");
        return std::nullopt;
    }
#endif
    const int flags = fcntl(socketFd, F_GETFL);
    if (flags < 0 || fcntl(socketFd, F_SETFL, flags | O_NONBLOCK) < 0)
    {
        perror("FRITZ!Box login nonblocking socket");
        return std::nullopt;
    }

    const auto waitFor = [&](short events) {
        while (!stop.stop_requested())
        {
            const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - Clock::now()).count();
            if (remaining <= 0)
                return false;
            pollfd descriptor{socketFd, events, 0};
            const int result = poll(&descriptor, 1, static_cast<int>(std::min<long long>(remaining, 100)));
            if (result > 0)
                return true;
            if (result < 0 && errno != EINTR)
                return false;
        }
        return false;
    };

    if (connect(socketFd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) < 0)
    {
        if (errno != EINPROGRESS || !waitFor(POLLOUT))
        {
            if (!stop.stop_requested())
                std::cerr << "Could not connect to FRITZ!Box login within the deadline.\n";
            return std::nullopt;
        }
        int error = 0;
        socklen_t errorSize = sizeof(error);
        if (getsockopt(socketFd, SOL_SOCKET, SO_ERROR, &error, &errorSize) < 0 || error != 0)
        {
            std::cerr << "Could not connect to FRITZ!Box login.\n";
            return std::nullopt;
        }
    }

    const std::string httpRequest =
        "GET /login_sid.lua?version=2 HTTP/1.0\r\n"
        "Host: fritz.box\r\n"
        "Connection: close\r\n"
        "\r\n";

    std::size_t sent = 0;
    while (sent < httpRequest.size())
    {
        if (!waitFor(POLLOUT))
        {
            if (!stop.stop_requested())
                std::cerr << "FRITZ!Box login request timed out.\n";
            return std::nullopt;
        }
#ifdef MSG_NOSIGNAL
        constexpr int sendFlags = MSG_NOSIGNAL;
#else
        constexpr int sendFlags = 0;
#endif
        const ssize_t count = send(socketFd, httpRequest.data() + sent,
                                   httpRequest.size() - sent, sendFlags);
        if (count < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
            continue;
        if (count <= 0)
        {
            std::cerr << "Could not send FRITZ!Box login request.\n";
            return std::nullopt;
        }
        sent += static_cast<std::size_t>(count);
    }

    std::string response;
    char buffer[4096];
    std::size_t bodyStart = std::string::npos;
    std::optional<std::size_t> contentLength;
    while (true)
    {
        if (!waitFor(POLLIN))
        {
            if (!stop.stop_requested())
                std::cerr << "FRITZ!Box login response timed out.\n";
            return std::nullopt;
        }
        const ssize_t received = recv(socketFd, buffer, sizeof(buffer), 0);
        if (received < 0 && (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK))
            continue;
        if (received < 0)
        {
            std::cerr << "Could not read FRITZ!Box login response.\n";
            return std::nullopt;
        }
        if (received == 0)
            break;

        response.append(buffer, static_cast<std::size_t>(received));
        if (response.size() > maxResponseSize)
        {
            std::cerr << "FRITZ!Box login response is too large.\n";
            return std::nullopt;
        }
        if (bodyStart == std::string::npos)
        {
            const auto headerEnd = response.find("\r\n\r\n");
            if (headerEnd != std::string::npos)
            {
                bodyStart = headerEnd + 4;
                std::string headers = response.substr(0, headerEnd);
                std::transform(headers.begin(), headers.end(), headers.begin(),
                    [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
                if (headers.find("\r\ntransfer-encoding:") != std::string::npos)
                {
                    std::cerr << "Unsupported FRITZ!Box login transfer encoding.\n";
                    return std::nullopt;
                }
                const auto header = headers.find("\r\ncontent-length:");
                if (header != std::string::npos)
                {
                    const auto value = headers.find_first_not_of(" \t", header + 17);
                    if (value == std::string::npos)
                    {
                        std::cerr << "Invalid FRITZ!Box login content length.\n";
                        return std::nullopt;
                    }
                    const auto end = headers.find("\r\n", value);
                    auto last = end == std::string::npos ? headers.size() : end;
                    while (last > value && (headers[last - 1] == ' ' || headers[last - 1] == '\t'))
                        --last;
                    std::size_t length = 0;
                    const auto parsed = std::from_chars(headers.data() + value,
                                                        headers.data() + last, length);
                    if (parsed.ec != std::errc{} || parsed.ptr != headers.data() + last ||
                        length > maxResponseSize)
                    {
                        std::cerr << "Invalid FRITZ!Box login content length.\n";
                        return std::nullopt;
                    }
                    contentLength = length;
                }
            }
        }
        if (contentLength && response.size() - bodyStart >= *contentLength)
            break;
    }

    if (bodyStart == std::string::npos ||
        (contentLength && response.size() - bodyStart < *contentLength) ||
        (response.rfind("HTTP/1.0 200 ", 0) != 0 &&
         response.rfind("HTTP/1.1 200 ", 0) != 0))
    {
        std::cerr << "Invalid FRITZ!Box login HTTP response.\n";
        return std::nullopt;
    }
    const auto bodySize = contentLength.value_or(response.size() - bodyStart);
    pugi::xml_document document;
    const auto parsed = document.load_buffer(response.data() + bodyStart, bodySize);
    const auto session = document.child("SessionInfo");
    if (!parsed || std::string_view(session.child("SID").text().as_string()).empty() ||
        std::string_view(session.child("Challenge").text().as_string()).empty())
    {
        std::cerr << "Invalid FRITZ!Box login XML response.\n";
        return std::nullopt;
    }
    for (const auto& user : session.child("Users").children("User"))
        if (std::string_view(user.attribute("last").value()) == "1")
            return std::string(user.text().as_string());
    return std::string{};
}

// ============================================================
// TR-064 SOAP request (Digest authentication in Tr064Client)
// ============================================================

std::string FritzBoxSetup::soapRequest(
    const std::string& controlUrl,
    const std::string& serviceType,
    const std::string& action,
    const std::string& arguments,
    const std::string& token)
{
    if (!box.isDetected() || username.empty() || password.empty())
    {
        std::cerr << "FRITZ!Box setup is not initialized.\n";
        return {};
    }

    return client().request(controlUrl, serviceType, action, arguments, token);
}

Tr064Client FritzBoxSetup::client() const
{
    Tr064Client client(box.getIp(), box.getHost(), tr064Port);
    client.setCredentials(username, password);
    return client;
}

// ============================================================
// FRITZ!Box second-factor authentication
// ============================================================

bool FritzBoxSetup::authorizeSecondFactor(std::string& token)
{
    return client().authorizeSecondFactor(
        token, [this](const std::string& message) { reportStatus(message); });
}

// ============================================================
// Find the existing FritzMonitor IP phone
// ============================================================

bool FritzBoxSetup::findMonitorPhone(int& clientIndex)
{
    clientIndex = -1;

    const std::string response = soapRequest(
        VOIP_CONTROL_URL,
        VOIP_SERVICE_TYPE,
        "X_AVM-DE_GetClients",
        "");

    std::string clientList;

    if (!extractClientList(response, clientList))
        return false;

    pugi::xml_document clientsDoc;

    const auto clientsResult =
        clientsDoc.load_string(clientList.c_str());

    if (!clientsResult)
    {
        std::cerr << "Could not parse IP telephone list: "
                  << clientsResult.description() << '\n';
        return false;
    }

    const pugi::xml_node list = clientsDoc.child("List");

    if (!list)
    {
        std::cerr << "Invalid IP telephone list structure.\n";
        return false;
    }

    for (const pugi::xml_node item : list.children("Item"))
    {
        const std::string clientUsername =
            item.child("X_AVM-DE_ClientUsername")
                .text().as_string();

        if (clientUsername != box.getSipUsername())
            continue;

        const pugi::xml_node indexNode =
            item.child("X_AVM-DE_ClientIndex");

        if (!indexNode)
        {
            std::cerr << "Missing client index for FritzMonitor.\n";
            return false;
        }

        const std::string value = indexNode.text().as_string();

        try
        {
            std::size_t parsedLength = 0;
            const int index = std::stoi(value, &parsedLength);

            if (parsedLength != value.length() ||
                index < 0 || index > 9)
            {
                std::cerr << "Invalid FritzMonitor client index: "
                          << value << '\n';
                return false;
            }

            clientIndex = index;

            std::cout << "Existing FritzMonitor phone found at index "
                      << clientIndex << ".\n";

            return true;
        }
        catch (...)
        {
            std::cerr << "Invalid FritzMonitor client index: "
                      << value << '\n';
            return false;
        }
    }

    return true;
}

// ============================================================
// Find the first free IP telephone client index
// ============================================================

int FritzBoxSetup::findFreeClientIndex()
{
    const std::string response = soapRequest(
        VOIP_CONTROL_URL,
        VOIP_SERVICE_TYPE,
        "X_AVM-DE_GetClients",
        "");

    std::string clientList;

    if (!extractClientList(response, clientList))
        return -1;

    pugi::xml_document clientsDoc;

    const auto clientsResult =
        clientsDoc.load_string(clientList.c_str());

    if (!clientsResult)
    {
        std::cerr << "Could not parse IP telephone list: "
                  << clientsResult.description() << '\n';
        return -1;
    }

    const pugi::xml_node list = clientsDoc.child("List");

    if (!list)
    {
        std::cerr << "Invalid IP telephone list structure.\n";
        return -1;
    }

    std::array<bool, 10> occupied{};

    for (const pugi::xml_node item : list.children("Item"))
    {
        const pugi::xml_node indexNode =
            item.child("X_AVM-DE_ClientIndex");

        if (!indexNode)
        {
            std::cerr << "Missing client index in response.\n";
            return -1;
        }

        const std::string value = indexNode.text().as_string();

        try
        {
            std::size_t parsedLength = 0;
            const int index = std::stoi(value, &parsedLength);

            if (parsedLength != value.length() ||
                index < 0 || index > 9)
            {
                std::cerr << "Invalid client index: "
                          << value << '\n';
                return -1;
            }

            occupied[index] = true;
        }
        catch (...)
        {
            std::cerr << "Invalid client index: "
                      << value << '\n';
            return -1;
        }
    }

    for (int index = 0; index < 10; ++index)
    {
        if (!occupied[index])
            return index;
    }

    std::cerr << "No free IP telephone index available (0-9).\n";
    return -2;
}

// ============================================================
// Create the FritzMonitor IP phone
// ============================================================

bool FritzBoxSetup::createMonitorPhone(const std::string& phonePassword)
{
    // Find a free client slot.
    reportStatus(Localization::tr("Finding an available phone slot..."));

    const int clientIndex = findFreeClientIndex();

    if (clientIndex < 0)
    {
        if (clientIndex == -2)
        {
            reportStatus(Localization::tr("No free FRITZ!Box phone slots available."));
            std::cerr << "No free FRITZ!Box phone slots available.\n";
        }
        else
        {
            reportStatus(Localization::tr("Could not determine a free phone slot."));
            std::cerr << "Could not determine a free phone slot.\n";
        }

        return false;
    }

    // Recheck the shared username immediately before creation.
    // If another instance created it in the meantime, reuse it.
    int existingIndex = -1;

    reportStatus(Localization::tr("Checking whether another FritzMonitor instance created the phone..."));

    if (!findMonitorPhone(existingIndex))
    {
        reportStatus(Localization::tr("Could not check for an existing FritzMonitor phone."));
        std::cerr << "Could not recheck existing FritzMonitor phones.\n";
        return false;
    }

    if (existingIndex >= 0)
    {
        std::cout << "FritzMonitor phone already exists at index "
                  << existingIndex << ". Nothing to create.\n";

        reportStatus(Localization::tr("Existing FritzMonitor phone found. Reusing it."));
        return true;
    }

    // Verify that the chosen slot is still free.
    // This avoids using a stale index if another phone was added.
    reportStatus(Localization::tr("Verifying the available phone slot..."));

    const int currentFreeIndex = findFreeClientIndex();

    if (currentFreeIndex < 0)
    {
        reportStatus(Localization::tr("Could not recheck the available phone slot."));
        std::cerr << "Could not recheck the free phone slot.\n";
        return false;
    }

    if (currentFreeIndex != clientIndex)
    {
        reportStatus(Localization::tr("Available phone slots changed. Please try again."));
        std::cerr << "Available phone slots changed. "
                  << "Please try again.\n";
        return false;
    }

    reportStatus(Localization::tr("Creating the FritzMonitor IP phone..."));

    std::cout << "Creating FritzMonitor phone at index "
              << clientIndex << "...\n";

    if (!writeMonitorPhone(clientIndex, phonePassword))
        return false;

    std::cout << "FritzMonitor phone created successfully!\n";
    reportStatus(Localization::tr("FritzMonitor phone created successfully!"));
    return true;
}

// ============================================================
// Write the FritzMonitor IP phone: creates it, or replaces the one
// already at this index
// ============================================================

bool FritzBoxSetup::writeMonitorPhone(int clientIndex, const std::string& phonePassword)
{
    // Empty numbers: the phone rings for every incoming call.
    std::ostringstream arguments;

    arguments
        << "<NewX_AVM-DE_ClientIndex>" << clientIndex
        << "</NewX_AVM-DE_ClientIndex>"
        << "<NewX_AVM-DE_ClientPassword>" << phonePassword
        << "</NewX_AVM-DE_ClientPassword>"
        << "<NewX_AVM-DE_ClientUsername>" << box.getSipUsername()
        << "</NewX_AVM-DE_ClientUsername>"
        << "<NewX_AVM-DE_PhoneName>" << box.getSipPhoneName()
        << "</NewX_AVM-DE_PhoneName>"
        << "<NewX_AVM-DE_ClientId></NewX_AVM-DE_ClientId>"
        << "<NewX_AVM-DE_OutGoingNumber></NewX_AVM-DE_OutGoingNumber>"
        << "<NewX_AVM-DE_InComingNumbers></NewX_AVM-DE_InComingNumbers>";

    std::string response = soapRequest(
        VOIP_CONTROL_URL,
        VOIP_SERVICE_TYPE,
        "X_AVM-DE_SetClient4",
        arguments.str());

    // The FRITZ!Box may require a second authentication factor.
    if (response.find("<errorCode>866</errorCode>")
        != std::string::npos)
    {
        reportStatus(Localization::tr("Additional authorization required."));

        std::string token;

        if (!authorizeSecondFactor(token))
            return false; // Preserve the specific authorization status.

        reportStatus(Localization::tr("Authorization successful. Setting up the phone..."));

        // Retry the exact same phone-creation request with the token.
        response = soapRequest(
            VOIP_CONTROL_URL,
            VOIP_SERVICE_TYPE,
            "X_AVM-DE_SetClient4",
            arguments.str(),
            token);
    }

    // Check the HTTP status.
    if (response.find(" 200 ") == std::string::npos)
    {
        reportStatus(Localization::tr("Could not set up the FritzMonitor phone."));
        std::cerr << "Failed to write the FritzMonitor phone.\n";
        return false;
    }

    std::string body;

    if (!extractHttpBody(response, body))
    {
        reportStatus(Localization::tr("Invalid response from the FRITZ!Box."));
        std::cerr << "Invalid HTTP response from FRITZ!Box.\n";
        return false;
    }

    // Parse the SOAP response.
    pugi::xml_document soapDoc;

    const auto parseResult = soapDoc.load_string(body.c_str());

    if (!parseResult)
    {
        reportStatus(Localization::tr("Could not read the answer to the phone setup."));
        std::cerr << "Could not parse SetClient4 SOAP response: "
                  << parseResult.description() << '\n';
        return false;
    }

    // A SOAP Fault may be returned even when the HTTP status is 200.
    const auto faultNode = soapDoc.select_node(
        "//*[local-name()='Fault']");

    if (faultNode)
    {
        reportStatus(Localization::tr("The FRITZ!Box reported an error while setting up the phone."));
        std::cerr << "FRITZ!Box returned a SOAP fault.\n";
        return false;
    }

    // Confirm that the expected SOAP action succeeded.
    const auto actionNode = soapDoc.select_node(
        "//*[local-name()='X_AVM-DE_SetClient4Response']");

    if (!actionNode)
    {
        reportStatus(Localization::tr("The FRITZ!Box did not confirm the phone setup."));
        std::cerr << "FRITZ!Box did not confirm the phone setup.\n";
        return false;
    }

    const auto numberNode = soapDoc.select_node(
        "//*[local-name()='NewX_AVM-DE_InternalNumber']");

    const std::string internalNumber =
        numberNode ? numberNode.node().text().as_string() : "";

    // Verify that the phone is at the requested index.
    reportStatus(Localization::tr("Verifying the phone..."));

    int verifiedIndex = -1;

    if (!findMonitorPhone(verifiedIndex) ||
        verifiedIndex != clientIndex)
    {
        reportStatus(Localization::tr("The phone setup could not be verified."));
        std::cerr << "The phone setup could not be verified.\n";
        return false;
    }

    if (!internalNumber.empty())
        std::cout << "Internal number: " << internalNumber << '\n';

    return true;
}
