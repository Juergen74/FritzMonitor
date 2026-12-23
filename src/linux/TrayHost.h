#pragma once

#include <QElapsedTimer>
#include <QThread>

#include <dbus/dbus.h>

#include <algorithm>
#include <memory>

inline bool waitForStatusNotifierHost(int timeoutMs)
{
    DBusError error = DBUS_ERROR_INIT;
    DBusConnection *connection = dbus_bus_get(DBUS_BUS_SESSION, &error);
    if (!connection) {
        dbus_error_free(&error);
        return false;
    }

    QElapsedTimer timer;
    timer.start();
    do {
        const std::unique_ptr<DBusMessage, decltype(&dbus_message_unref)> request(
            dbus_message_new_method_call(
                "org.kde.StatusNotifierWatcher",
                "/StatusNotifierWatcher",
                "org.freedesktop.DBus.Properties",
                "Get"),
            dbus_message_unref);
        if (!request)
            return false;

        dbus_message_set_auto_start(request.get(), FALSE);
        const char *interface = "org.kde.StatusNotifierWatcher";
        const char *property = "IsStatusNotifierHostRegistered";
        if (!dbus_message_append_args(
                request.get(),
                DBUS_TYPE_STRING, &interface,
                DBUS_TYPE_STRING, &property,
                DBUS_TYPE_INVALID))
            return false;

        const int remainingMs = timeoutMs - static_cast<int>(timer.elapsed());
        const int callTimeoutMs = std::clamp(remainingMs, 1, 250);
        dbus_error_free(&error);
        DBusMessage *rawResponse = dbus_connection_send_with_reply_and_block(
            connection, request.get(), callTimeoutMs, &error);
        const std::unique_ptr<DBusMessage, decltype(&dbus_message_unref)> response(
            rawResponse, dbus_message_unref);
        if (response && dbus_message_get_type(response.get()) == DBUS_MESSAGE_TYPE_METHOD_RETURN) {
            DBusMessageIter argument;
            DBusMessageIter value;
            dbus_message_iter_init(response.get(), &argument);
            if (dbus_message_iter_get_arg_type(&argument) == DBUS_TYPE_VARIANT) {
                dbus_message_iter_recurse(&argument, &value);
                if (dbus_message_iter_get_arg_type(&value) == DBUS_TYPE_BOOLEAN) {
                    dbus_bool_t registered = FALSE;
                    dbus_message_iter_get_basic(&value, &registered);
                    if (registered)
                        return true;
                }
            }
        }
        if (timer.elapsed() < timeoutMs)
            QThread::msleep(static_cast<unsigned long>(std::min(
                100, timeoutMs - static_cast<int>(timer.elapsed()))));
    } while (timer.elapsed() < timeoutMs);

    dbus_error_free(&error);
    return false;
}
