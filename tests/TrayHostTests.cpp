#include "TrayHost.h"

#include <QCoreApplication>
#include <QProcess>
#include <QTimer>

#include <dbus/dbus.h>

#include <iostream>

class FakeWatcher
{
public:
    explicit FakeWatcher(DBusConnection *connection)
        : connection(connection)
    {
    }

    void dispatch()
    {
        dbus_connection_read_write(connection, 0);
        while (DBusMessage *message = dbus_connection_pop_message(connection)) {
            if (dbus_message_is_method_call(
                    message, "org.freedesktop.DBus.Properties", "Get")) {
                DBusMessage *reply = dbus_message_new_method_return(message);
                if (reply) {
                    DBusMessageIter arguments;
                    DBusMessageIter variant;
                    dbus_message_iter_init_append(reply, &arguments);
                    const dbus_bool_t registered = ready ? TRUE : FALSE;
                    if (dbus_message_iter_open_container(
                            &arguments, DBUS_TYPE_VARIANT, DBUS_TYPE_BOOLEAN_AS_STRING, &variant) &&
                        dbus_message_iter_append_basic(&variant, DBUS_TYPE_BOOLEAN, &registered)) {
                        dbus_message_iter_close_container(&arguments, &variant);
                        dbus_connection_send(connection, reply, nullptr);
                    }
                    dbus_message_unref(reply);
                }
            }
            dbus_message_unref(message);
        }
    }

    bool ready = false;

private:
    DBusConnection *connection;
};

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    if (app.arguments().contains(QStringLiteral("--watcher"))) {
        DBusError error = DBUS_ERROR_INIT;
        DBusConnection *connection = dbus_bus_get_private(DBUS_BUS_SESSION, &error);
        if (!connection || dbus_bus_request_name(
                connection,
                "org.kde.StatusNotifierWatcher",
                DBUS_NAME_FLAG_DO_NOT_QUEUE,
                &error) != DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER) {
            dbus_error_free(&error);
            if (connection)
                dbus_connection_close(connection);
            if (connection)
                dbus_connection_unref(connection);
            return 1;
        }
        dbus_error_free(&error);

        FakeWatcher watcher(connection);
        QTimer dispatchTimer;
        QObject::connect(&dispatchTimer, &QTimer::timeout, [&watcher] {
            watcher.dispatch();
        });
        dispatchTimer.start(10);
        QTimer::singleShot(800, &app, [&watcher] { watcher.ready = true; });
        const int result = app.exec();
        dbus_connection_close(connection);
        dbus_connection_unref(connection);
        return result;
    }

    if (waitForStatusNotifierHost(250)) {
        std::cerr << "Reported a host when none was registered\n";
        return 1;
    }

    QProcess watcher;
    watcher.start(app.applicationFilePath(), {QStringLiteral("--watcher")});
    if (!watcher.waitForStarted(2000)) {
        std::cerr << "Could not start the fake tray watcher\n";
        return 1;
    }

    QElapsedTimer timer;
    timer.start();
    const bool ready = waitForStatusNotifierHost(4000);
    const auto elapsed = timer.elapsed();
    watcher.terminate();
    if (!watcher.waitForFinished(2000)) {
        watcher.kill();
        watcher.waitForFinished();
    }
    if (!ready || elapsed < 400 || elapsed >= 4000) {
        std::cerr << "Did not wait for the delayed tray host\n";
        return 1;
    }
    return 0;
}
