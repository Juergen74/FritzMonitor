#pragma once

#include <QDBusConnection>
#include <QObject>
#include <QString>

// One FritzMonitor per user session. The running instance owns the D-Bus name
// io.github.juergen74.FritzMonitor and offers Dial(s) there. A second start,
// such as "FritzMonitor tel:+4930..." from a tel: link, hands its number to
// the running instance and exits.
//
// Dial() only asks for a confirmation popup; nothing is dialed without a click.
class DialService : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "io.github.juergen74.FritzMonitor1")

public:
    static constexpr auto serviceName = "io.github.juergen74.FritzMonitor";
    static constexpr auto objectPath = "/io/github/juergen74/FritzMonitor";
    static constexpr auto interfaceName = "io.github.juergen74.FritzMonitor1";

    // Longer texts are cut before they reach the popup.
    static constexpr int maxNumberLength = 256;

    using QObject::QObject;

public slots:
    // A tel: link or a plain number; an empty text just shows the popup.
    void Dial(const QString &number);

signals:
    void dialRequested(const QString &number);
};

enum class InstanceRole
{
    Primary,   // This process owns the name and serves Dial().
    Secondary, // Another FritzMonitor owns the name.
    Alone,     // No session bus or the name could not be taken: run anyway.
};

// Exports service on the bus and tries to own the name, without queueing
// for it. Call once, before the event loop runs.
InstanceRole claimInstance(const QDBusConnection &bus, DialService &service);

// Hands a number to the instance that owns the name. Returns an empty string
// on success, else the D-Bus error for the log.
QString forwardDial(const QDBusConnection &bus, const QString &number, int timeoutMs = 10000);

// The number or tel: link FritzMonitor was started with (desktop file "%u"),
// or an empty string. Options starting with "-" are skipped.
QString startupNumber(const QStringList &arguments);
