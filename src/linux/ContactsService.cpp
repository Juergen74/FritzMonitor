#include "ContactsService.h"

#include "CallPresentation.h"
#include "PhoneNumber.h"
#include "VCardContacts.h"

#include <QDBusError>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QMap>
#include <QStringList>
#include <QVariantMap>
#include <QtDebug>

#include <algorithm>

using NumberTable = QMap<QString, QStringList>;
using ContactDetails = QList<QVariantMap>;

namespace
{
QDBusMessage serviceCall(const char *method)
{
    return QDBusMessage::createMethodCall(QString::fromLatin1(ContactsService::serviceName),
                                          QString::fromLatin1(ContactsService::objectPath),
                                          QString::fromLatin1(ContactsService::interfaceName),
                                          QString::fromLatin1(method));
}
}

bool contactsServiceMissing(const QDBusError &error)
{
    const auto name = error.name();
    return error.type() == QDBusError::ServiceUnknown
        || name == QLatin1String("org.freedesktop.DBus.Error.NameHasNoOwner")
        // Activation failures (the .service file is there, the program is not).
        || name.startsWith(QLatin1String("org.freedesktop.DBus.Error.Spawn."));
}

std::string callerName(const ContactsService &service, const VCardContacts &imported,
                       std::string_view number)
{
    return service.isAvailable() ? service.nameForNumber(number) : imported.nameForNumber(number);
}

ContactsService::ContactsService(const QDBusConnection &bus, QObject *parent)
    : QObject(parent)
    , bus(bus)
{
    qDBusRegisterMetaType<NumberTable>();
    qDBusRegisterMetaType<ContactDetails>();
    retryTimer.setSingleShot(true);
    connect(&retryTimer, &QTimer::timeout, this, &ContactsService::fetch);
}

void ContactsService::setRetryDelays(int firstMs, int maxMs)
{
    firstRetryMs = firstMs;
    maxRetryMs = std::max(firstMs, maxMs);
    nextRetryMs = firstMs;
}

void ContactsService::start()
{
    if (started)
        return;
    started = true;
    if (!bus.isConnected()) {
        qWarning("FritzMonitor: No session bus; caller names come from the imported contacts only.");
        return;
    }

    const auto name = QString::fromLatin1(serviceName);
    ownerWatcher = new QDBusServiceWatcher(name, bus, QDBusServiceWatcher::WatchForOwnerChange, this);
    connect(ownerWatcher, &QDBusServiceWatcher::serviceOwnerChanged,
            this, &ContactsService::onOwnerChanged);
    bus.connect(name, QString::fromLatin1(objectPath), QString::fromLatin1(interfaceName),
                QStringLiteral("ContactsChanged"), this, SLOT(onContactsChanged(qulonglong)));
    fetch();
}

void ContactsService::fetch()
{
    retryTimer.stop();
    const quint64 request = ++latestRequest;
    // Auto-start stays on: the first call starts contactsd when it is installed.
    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(serviceCall("GetAllNumbers")), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, request](QDBusPendingCallWatcher *call) {
        onFetched(call, request);
    });
}

void ContactsService::onFetched(QDBusPendingCallWatcher *watcher, quint64 request)
{
    watcher->deleteLater();
    // A newer fetch was started (the table changed again); its answer counts.
    if (request != latestRequest)
        return;

    const QDBusPendingReply<NumberTable> reply = *watcher;
    if (reply.isError()) {
        const auto error = reply.error();
        if (contactsServiceMissing(error)) {
            // Not installed: the imported copy is used until the name gets an owner.
            names.clear();
            setAvailable(false);
            return;
        }
        // A passing failure keeps the last table (or the imported copy) and asks again.
        qWarning().noquote() << QStringLiteral("FritzMonitor: Could not load names from the Contacts app: %1")
                                    .arg(error.message());
        scheduleRetry();
        return;
    }

    std::unordered_map<std::string, std::vector<std::string>> table;
    const auto value = reply.value();
    table.reserve(static_cast<std::size_t>(value.size()));
    for (auto it = value.cbegin(); it != value.cend(); ++it) {
        if (it.value().isEmpty())
            continue;
        auto &entry = table[it.key().toStdString()];
        entry.reserve(static_cast<std::size_t>(it.value().size()));
        for (const auto &name : it.value())
            entry.push_back(name.toStdString());
    }
    names = std::move(table);
    nextRetryMs = firstRetryMs;
    setAvailable(true);
    emit contactsReloaded();
}

void ContactsService::scheduleRetry()
{
    retryTimer.start(nextRetryMs);
    nextRetryMs = std::min(nextRetryMs * 2, maxRetryMs);
}

void ContactsService::setAvailable(bool value)
{
    if (available == value)
        return;
    available = value;
    emit availabilityChanged(available);
}

void ContactsService::onContactsChanged(qulonglong)
{
    fetch();
}

void ContactsService::onOwnerChanged(const QString &, const QString &, const QString &newOwner)
{
    if (!newOwner.isEmpty()) {
        // Installed, restarted or started by someone else.
        fetch();
        return;
    }
    // Gone. Asking again starts it if it is still installed (and only stopped
    // or restarting); if it was removed, the answer is ServiceUnknown.
    ++latestRequest;
    retryTimer.start(firstRetryMs);
}

std::string ContactsService::nameForNumber(std::string_view number) const
{
    const auto key = PhoneNumber::germanMatchKey(number);
    if (key.empty())
        return {};
    const auto it = names.find(key);
    return it == names.end() ? std::string{} : CallPresentation::joinContactNames(it->second);
}

void ContactsService::showContact(const QString &number)
{
    if (!available || number.isEmpty())
        return;
    auto lookup = serviceCall("LookupNumberDetailed");
    lookup << number;
    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(lookup), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *call) {
        call->deleteLater();
        const QDBusPendingReply<ContactDetails> reply = *call;
        if (reply.isError() || reply.value().isEmpty())
            return;
        const auto uid = reply.value().first().value(QStringLiteral("uid")).toString();
        if (uid.isEmpty())
            return;
        auto show = serviceCall("ShowContact");
        show << uid;
        bus.asyncCall(show);
    });
}
