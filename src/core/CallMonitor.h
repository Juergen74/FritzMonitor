#pragma once

#include <chrono>
#include <functional>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>

// Reads the FRITZ!Box call monitor (TCP port 1012), which reports each call
// as one text line, such as
//   21.12.26 13:22:48;CALL;0;11;0301234567;01713920012;SIP0;
//   21.12.26 13:22:55;CONNECT;0;11;01713920012;
//   21.12.26 13:23:40;DISCONNECT;0;45;
// It is off on a new box; dialing #96*5* on a phone of the box turns it on
// (#96*4* turns it off). FritzMonitor only uses it to see whether a call it
// started through the dial helper was answered, because TR-064 cannot hang
// up a call that is already connected.
class CallMonitor
{
public:
    static constexpr int DefaultPort = 1012;

    enum class Kind
    {
        Ring,       // Incoming call.
        Call,       // Outgoing call: number is the called number.
        Connect,    // The call was answered.
        Disconnect, // The call ended (also when nobody answered).
    };

    struct Event
    {
        Kind kind = Kind::Call;
        std::string connectionId;
        std::string number; // Called (Call), caller (Ring) or other side (Connect).
    };

    // One line of the call monitor; nullopt for anything else.
    static std::optional<Event> parseLine(std::string_view line);

    enum class CallState
    {
        Waiting,  // The box has not started the call yet (or it is ringing).
        Answered, // The other side picked up.
        Ended,    // The call is over.
    };

    // Follows one outgoing call by its number through the events.
    class Tracker
    {
    public:
        explicit Tracker(std::string dialedNumber);

        // Returns true when the state changed.
        bool feed(const Event& event);
        CallState state() const { return current; }

    private:
        bool matches(std::string_view number) const;

        std::string dialed;
        std::string dialedKey;
        std::string connectionId;
        CallState current = CallState::Waiting;
    };

    CallMonitor(std::string ip, int port = DefaultPort);
    ~CallMonitor();
    CallMonitor(const CallMonitor&) = delete;
    CallMonitor& operator=(const CallMonitor&) = delete;

    // Opens the connection. False when the box refuses it (call monitor
    // off) or does not answer within timeout.
    bool connect(std::chrono::milliseconds timeout = std::chrono::milliseconds(1500));
    bool isConnected() const { return socketFd >= 0; }

    // Follows the call to dialedNumber on the open connection and reports
    // Answered and Ended through onChange. Returns once the call ended, when
    // no matching call was answered within waitLimit, when the connection
    // breaks, or when stop is requested. Blocks: run it on its own thread.
    void watch(std::stop_token stop, std::string dialedNumber, const std::function<void(CallState)>& onChange,
               std::chrono::milliseconds waitLimit = std::chrono::minutes(3));

private:
    void disconnect();

    std::string ip;
    int port;
    int socketFd = -1;
};
