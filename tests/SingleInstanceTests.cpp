// Runs on a private session bus (dbus-run-session). The test process is the
// running FritzMonitor; it starts itself again with "--instance" to play a
// second FritzMonitor started from a tel: link.

#include "SingleInstance.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QElapsedTimer>
#include <QProcess>
#include <QStringList>

#include <functional>
#include <iostream>

namespace
{
bool success = true;

void check(bool condition, const char *what)
{
    if (!condition) {
        std::cerr << "FAILED: " << what << '\n';
        success = false;
    }
}

bool waitFor(const std::function<bool()> &condition, int timeoutMs = 5000)
{
    QElapsedTimer timer;
    timer.start();
    while (!condition()) {
        if (timer.elapsed() > timeoutMs)
            return false;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    return true;
}

// The second instance, as main() does it. Exit codes: 0 handed over,
// 1 hand-over failed, 3 already running without a number, 4 became primary.
int runInstance(const QStringList &arguments)
{
    DialService service;
    const auto bus = QDBusConnection::sessionBus();
    const auto number = startupNumber(arguments);
    switch (claimInstance(bus, service)) {
    case InstanceRole::Primary:
        return 4;
    case InstanceRole::Alone:
        return 5;
    case InstanceRole::Secondary:
        break;
    }
    if (number.isEmpty())
        return 3;
    const auto error = forwardDial(bus, number);
    if (!error.isEmpty())
        std::cerr << error.toStdString() << '\n';
    return error.isEmpty() ? 0 : 1;
}

int startInstance(const QStringList &arguments)
{
    QProcess process;
    process.setProcessChannelMode(QProcess::ForwardedChannels);
    process.start(QCoreApplication::applicationFilePath(), QStringList{QStringLiteral("--instance")} + arguments);
    // Keep serving Dial() while the second instance waits for its answer.
    if (!waitFor([&] { return process.state() == QProcess::NotRunning; }, 15000)) {
        process.kill();
        process.waitForFinished();
        return -1;
    }
    return process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1;
}

void testStartupNumber()
{
    const auto parse = [](QStringList arguments) {
        arguments.prepend(QStringLiteral("/usr/bin/FritzMonitor"));
        return startupNumber(arguments);
    };
    check(parse({}).isEmpty(), "no argument means no number");
    check(parse({QStringLiteral("tel:+4930123")}) == QStringLiteral("tel:+4930123"), "tel: link is taken");
    check(parse({QStringLiteral("--verbose"), QStringLiteral("030 123")}) == QStringLiteral("030 123"),
          "options are skipped");
    check(parse({QString(1000, QLatin1Char('1'))}).size() == DialService::maxNumberLength,
          "long arguments are cut");
}
}

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    if (argc > 1 && QString::fromLocal8Bit(argv[1]) == QLatin1String("--instance")) {
        auto arguments = QCoreApplication::arguments();
        arguments.removeAt(1);
        return runInstance(arguments);
    }

    testStartupNumber();

    auto bus = QDBusConnection::sessionBus();
    check(bus.isConnected(), "session bus available");

    // Nobody runs yet: handing over fails instead of starting anything.
    check(!forwardDial(bus, QStringLiteral("030 123"), 2000).isEmpty(), "hand-over without a running instance fails");

    DialService service;
    QStringList requested;
    QObject::connect(&service, &DialService::dialRequested, [&](const QString &number) { requested << number; });
    check(claimInstance(bus, service) == InstanceRole::Primary, "first instance owns the name");

    check(startInstance({QStringLiteral("tel:+49-30-5550100")}) == 0, "second instance hands its link over");
    check(waitFor([&] { return requested.size() == 1; }), "running instance received the link");
    check(!requested.isEmpty() && requested.first() == QStringLiteral("tel:+49-30-5550100"),
          "link arrives unchanged");

    check(startInstance({}) == 3, "second instance without a number just quits");
    QCoreApplication::processEvents();
    check(requested.size() == 1, "start without a number asks for nothing");

    // A direct call through the bus, as any session program could make.
    requested.clear();
    check(forwardDial(bus, QString(1000, QLatin1Char('7'))).isEmpty(), "direct Dial call is answered");
    check(waitFor([&] { return requested.size() == 1; }), "direct Dial call arrives");
    check(!requested.isEmpty() && requested.first().size() == DialService::maxNumberLength,
          "long numbers are cut");

    // After the running instance quits, the next start runs on its own.
    bus.interface()->unregisterService(QString::fromLatin1(DialService::serviceName));
    check(startInstance({QStringLiteral("tel:030123")}) == 4, "next start becomes the running instance");

    if (success)
        std::cout << "All single-instance tests passed.\n";
    return success ? 0 : 1;
}
