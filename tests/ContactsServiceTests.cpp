// Runs on a private session bus (dbus-run-session). A second connection in the
// same process plays contactsd, so the test controls when the name has an owner.

#include "ContactsService.h"
#include "Localization.h"
#include "VCardContacts.h"

#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusContext>
#include <QDBusError>
#include <QDBusMessage>
#include <QDBusMetaType>
#include <QElapsedTimer>
#include <QMap>
#include <QStringList>
#include <QVariantMap>

#include <functional>
#include <iostream>
#include <string>

using NumberTable = QMap<QString, QStringList>;
using ContactDetails = QList<QVariantMap>;

class FakeContactsd : public QObject, protected QDBusContext
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "io.github.juergen74.Contacts1")

public:
    NumberTable table;
    int failuresLeft = 0;
    int fetches = 0;
    QString shownUid;

public slots:
    NumberTable GetAllNumbers()
    {
        ++fetches;
        if (failuresLeft > 0) {
            --failuresLeft;
            sendErrorReply(QStringLiteral("io.github.juergen74.Contacts1.Error.Failed"),
                           QStringLiteral("store not readable"));
            return {};
        }
        return table;
    }

    ContactDetails LookupNumberDetailed(const QString &number)
    {
        if (number != QStringLiteral("030 5550100"))
            return {};
        return {QVariantMap{{QStringLiteral("uid"), QStringLiteral("uid-juergen")},
                            {QStringLiteral("name"), QStringLiteral("Jürgen Müller")}},
                QVariantMap{{QStringLiteral("uid"), QStringLiteral("uid-anna")},
                            {QStringLiteral("name"), QStringLiteral("Anna Müller")}}};
    }

    void ShowContact(const QString &uid) { shownUid = uid; }

signals:
    void ContactsChanged(qulonglong generation);
};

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

bool waitFor(const std::function<bool()> &condition, int timeoutMs = 3000)
{
    QElapsedTimer timer;
    timer.start();
    while (!condition()) {
        if (timer.elapsed() > timeoutMs)
            return false;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    }
    return true;
}

// Lets queued D-Bus traffic settle, for checks that something did NOT happen.
void settle(int ms = 200)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < ms)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
}

const char *importedCard =
    "BEGIN:VCARD\nVERSION:3.0\nFN:Imported Only\nTEL:030 5550199\nEND:VCARD\n"
    "BEGIN:VCARD\nVERSION:3.0\nFN:Imported Juergen\nTEL:030 5550100\nEND:VCARD\n";
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    Localization::setLanguage("en");
    qDBusRegisterMetaType<NumberTable>();
    qDBusRegisterMetaType<ContactDetails>();

    auto fakeBus = QDBusConnection::connectToBus(QDBusConnection::SessionBus, QStringLiteral("fake-contactsd"));
    if (!fakeBus.isConnected() || !QDBusConnection::sessionBus().isConnected()) {
        std::cerr << "No session bus; run under dbus-run-session\n";
        return 1;
    }
    FakeContactsd fake;
    fake.table = {
        {QStringLiteral("+49305550100"), {QStringLiteral("Jürgen Müller"), QStringLiteral("Anna Müller")}},
        {QStringLiteral("+491515550101"), {QStringLiteral("Anna Müller")}},
    };
    if (!fakeBus.registerObject(QString::fromLatin1(ContactsService::objectPath), &fake,
                                QDBusConnection::ExportAllSlots | QDBusConnection::ExportAllSignals)) {
        std::cerr << "Could not export the fake service\n";
        return 1;
    }
    const auto name = QString::fromLatin1(ContactsService::serviceName);
    const auto imported = VCardContacts::parse(importedCard);

    // 1. Service missing: the imported copy is used.
    {
        ContactsService service;
        service.setRetryDelays(50, 200);
        service.start();
        settle();
        check(!service.isAvailable(), "missing service is reported as not available");
        check(callerName(service, imported, "030 5550199") == "Imported Only",
              "missing service falls back to the imported copy");

        // 2. The service appears later: picked up without a restart, .vcf ignored.
        int availabilityChanges = 0;
        QObject::connect(&service, &ContactsService::availabilityChanged, [&](bool) { ++availabilityChanges; });
        check(fakeBus.registerService(name), "fake service takes the bus name");
        check(waitFor([&] { return service.isAvailable(); }), "service appearing later is picked up");
        check(availabilityChanges == 1, "availability changed once");
        check(callerName(service, imported, "+49 30 5550100") == "Jürgen Müller / Anna Müller",
              "shared number shows every name from the Contacts app");
        check(callerName(service, imported, "01515550101") == "Anna Müller",
              "national number matches the service's key");
        check(callerName(service, imported, "030 5550199").empty(),
              "imported copy is ignored while the service is there");
        check(callerName(service, imported, "**610").empty(), "box codes have no name");

        // 3. ContactsChanged: the table is fetched again.
        fake.table[QStringLiteral("+49305550199")] = {QStringLiteral("New Neighbour")};
        fake.table.remove(QStringLiteral("+491515550101"));
        const int before = fake.fetches;
        emit fake.ContactsChanged(2);
        check(waitFor([&] { return service.nameForNumber("030 5550199") == "New Neighbour"; }),
              "change signal reloads the table");
        check(fake.fetches == before + 1, "change signal fetched exactly once");
        check(service.nameForNumber("0151 5550101").empty(), "removed number is gone after the reload");

        // 4. Show contact: first UID for the number is opened.
        service.showContact(QStringLiteral("030 5550100"));
        check(waitFor([&] { return fake.shownUid == QStringLiteral("uid-juergen"); }),
              "show contact opens the first matching contact");

        // 5. The service goes away (uninstalled): back to the imported copy.
        check(fakeBus.unregisterService(name), "fake service releases the bus name");
        check(waitFor([&] { return !service.isAvailable(); }), "service going away is noticed");
        check(callerName(service, imported, "030 5550199") == "Imported Only",
              "imported copy is used again after the service left");
        check(callerName(service, imported, "030 5550100") == "Imported Juergen",
              "only the imported copy's names are used after the service left");
    }

    // 6. Service already there at start: table loaded at start.
    check(fakeBus.registerService(name), "fake service takes the bus name again");
    {
        ContactsService service;
        service.setRetryDelays(50, 200);
        service.start();
        check(waitFor([&] { return service.isAvailable(); }), "table loaded at start");
        check(service.nameForNumber("+49 (0)30 5550100") == "Jürgen Müller / Anna Müller",
              "lookup at start");
    }

    // 7. A passing failure is retried; it does not count as "not installed".
    {
        fake.failuresLeft = 2;
        const int before = fake.fetches;
        ContactsService service;
        service.setRetryDelays(50, 200);
        service.start();
        check(waitFor([&] { return service.isAvailable(); }), "fetch is retried after a failure");
        check(fake.fetches == before + 3, "two failed fetches, then one that worked");

        // A failed reload keeps the last table.
        fake.failuresLeft = 1;
        emit fake.ContactsChanged(3);
        check(waitFor([&] { return fake.failuresLeft == 0; }), "reload attempted");
        settle(20);
        check(service.isAvailable() && service.nameForNumber("030 5550199") == "New Neighbour",
              "failed reload keeps the last table");
        check(waitFor([&] { return fake.fetches == before + 5; }), "failed reload is retried");
    }

    // 8. Errors that mean "not installed".
    check(contactsServiceMissing(QDBusError(QDBusError::ServiceUnknown, {})), "ServiceUnknown means missing");
    check(contactsServiceMissing(QDBusError(QDBusMessage::createError(
              QStringLiteral("org.freedesktop.DBus.Error.NameHasNoOwner"), QStringLiteral("x")))), "NameHasNoOwner means missing");
    check(contactsServiceMissing(QDBusError(QDBusMessage::createError(
              QStringLiteral("org.freedesktop.DBus.Error.Spawn.ExecFailed"), QStringLiteral("no such file")))),
          "failed activation means missing");
    check(!contactsServiceMissing(QDBusError(QDBusError::NoReply, {})), "a timeout is a passing failure");
    check(!contactsServiceMissing(QDBusError(QDBusMessage::createError(
              QStringLiteral("io.github.juergen74.Contacts1.Error.Failed"), QStringLiteral("x")))),
          "a service error is a passing failure");

    if (success)
        std::cout << "All ContactsService tests passed\n";
    return success ? 0 : 1;
}

#include "ContactsServiceTests.moc"
