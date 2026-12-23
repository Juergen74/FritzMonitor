#pragma once

#include <QDBusConnection>
#include <QObject>
#include <QString>
#include <QTimer>

#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

class QDBusError;
class QDBusPendingCallWatcher;
class QDBusServiceWatcher;
class VCardContacts;

// Caller names from the Contacts app's contactsd service (docs/DBUS_API.md in
// the Contacts repository). The whole number table is kept in memory, so a
// ringing phone never waits for D-Bus: the table is fetched at start, again
// after every ContactsChanged signal, and whenever the service gets a new
// owner on the bus. All members are used from the Qt event loop's thread.
class ContactsService : public QObject
{
    Q_OBJECT

public:
    static constexpr auto serviceName = "io.github.juergen74.Contacts";
    static constexpr auto objectPath = "/io/github/juergen74/Contacts";
    static constexpr auto interfaceName = "io.github.juergen74.Contacts1";

    explicit ContactsService(const QDBusConnection &bus = QDBusConnection::sessionBus(),
                             QObject *parent = nullptr);

    // Subscribes to the service's signals and fetches the table. The first
    // call starts contactsd through D-Bus activation when it is installed.
    void start();

    // True once the table was loaded and until the service is found missing.
    // While true, the imported .vcf copy is not used at all.
    bool isAvailable() const { return available; }

    // The names for a caller's number as the phone shows it, joined like
    // "A / B", or empty when no contact has the number.
    std::string nameForNumber(std::string_view number) const;

    // Opens the first contact with this number in the Contacts window.
    void showContact(const QString &number);

    // How long to wait before asking again after a failed fetch, in ms.
    void setRetryDelays(int firstMs, int maxMs);

signals:
    void availabilityChanged(bool available);
    void contactsReloaded();

private slots:
    void onContactsChanged(qulonglong generation);
    void onOwnerChanged(const QString &name, const QString &oldOwner, const QString &newOwner);

private:
    void fetch();
    void onFetched(QDBusPendingCallWatcher *watcher, quint64 request);
    void setAvailable(bool value);
    void scheduleRetry();

    QDBusConnection bus;
    QDBusServiceWatcher *ownerWatcher = nullptr;
    QTimer retryTimer;
    int firstRetryMs = 2000;
    int maxRetryMs = 60000;
    int nextRetryMs = 2000;
    quint64 latestRequest = 0;
    bool available = false;
    bool started = false;
    std::unordered_map<std::string, std::vector<std::string>> names;
};

// True when the D-Bus error means contactsd is not installed (or its
// activation file points at nothing), as opposed to a passing failure.
bool contactsServiceMissing(const QDBusError &error);

// The source rule: names come only from the Contacts app while its service is
// there; the imported .vcf copy is used only when it is not.
std::string callerName(const ContactsService &service, const VCardContacts &imported,
                       std::string_view number);
