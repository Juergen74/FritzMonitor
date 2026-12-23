#include "SingleInstance.h"

#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QStringList>
#include <QtDebug>

void DialService::Dial(const QString &number)
{
    emit dialRequested(number.left(maxNumberLength));
}

InstanceRole claimInstance(const QDBusConnection &bus, DialService &service)
{
    if (!bus.isConnected()) {
        qWarning("FritzMonitor: No session bus; tel: links cannot reach this instance.");
        return InstanceRole::Alone;
    }

    // Export first, so Dial() works the moment the name is ours.
    auto connection = bus;
    if (!connection.registerObject(QString::fromLatin1(DialService::objectPath), &service,
                                   QDBusConnection::ExportAllSlots)) {
        qWarning("FritzMonitor: Could not export the dial service on the session bus.");
        return InstanceRole::Alone;
    }

    const auto reply = connection.interface()->registerService(
        QString::fromLatin1(DialService::serviceName),
        QDBusConnectionInterface::DontQueueService,
        QDBusConnectionInterface::DontAllowReplacement);
    if (!reply.isValid()) {
        qWarning().noquote() << "FritzMonitor: Could not claim the D-Bus name:" << reply.error().message();
        connection.unregisterObject(QString::fromLatin1(DialService::objectPath));
        return InstanceRole::Alone;
    }
    if (reply.value() == QDBusConnectionInterface::ServiceRegistered)
        return InstanceRole::Primary;

    connection.unregisterObject(QString::fromLatin1(DialService::objectPath));
    return InstanceRole::Secondary;
}

QString forwardDial(const QDBusConnection &bus, const QString &number, int timeoutMs)
{
    auto call = QDBusMessage::createMethodCall(QString::fromLatin1(DialService::serviceName),
                                               QString::fromLatin1(DialService::objectPath),
                                               QString::fromLatin1(DialService::interfaceName),
                                               QStringLiteral("Dial"));
    call << number;
    // Never start another FritzMonitor through activation from here.
    call.setAutoStartService(false);
    const auto reply = bus.call(call, QDBus::Block, timeoutMs);
    if (reply.type() == QDBusMessage::ErrorMessage)
        return reply.errorName() + QStringLiteral(": ") + reply.errorMessage();
    return {};
}

QString startupNumber(const QStringList &arguments)
{
    for (qsizetype i = 1; i < arguments.size(); ++i) {
        const auto &argument = arguments.at(i);
        if (!argument.isEmpty() && !argument.startsWith(QLatin1Char('-')))
            return argument.left(DialService::maxNumberLength);
    }
    return {};
}
