#pragma once

#include <QDialog>
#include <QString>

#include <functional>
#include <stop_token>
#include <thread>

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSettings;

// The "Dialing..." window: turns calling through the FRITZ!Box dial helper
// (Wählhilfe) on or off, keeps the box login in the system keyring and the
// phone for dialing in the settings.
//
// Everything that talks to the box or the keyring runs on one worker thread,
// one task at a time; results come back on the Qt event loop.
class DialingDialog : public QDialog
{
public:
    // Settings key of the phone the dial helper rings. Dialing is on while
    // it is set (the login is then in the keyring).
    static QString phoneKey();

    explicit DialingDialog(QSettings& settings, QWidget* parent = nullptr);
    ~DialingDialog() override;

    // Shows the window and loads the stored login and the box's phones.
    void present();

    // Stops a running task (the box confirmation wait included) and waits
    // for it; used when FritzMonitor quits.
    void stopWorker();

private:
    void run(std::function<void(std::stop_token)> task);
    void setBusy(bool busy);
    void setStatus(const QString& text);
    void report(const QString& text); // From the worker thread.
    void finish(std::function<void()> update); // From the worker thread.
    void updateButtons();

    void loadPhones();
    void save();
    void turnOff();
    void showPhones(const std::vector<std::string>& phones, const std::string& current);

    QSettings& settings;
    QLineEdit* usernameField;
    QLineEdit* passwordField;
    QComboBox* phoneBox;
    QPushButton* loadButton;
    QPushButton* offButton;
    QPushButton* saveButton;
    QLabel* status;
    bool busy = false;
    bool loginStored = false;
    std::jthread worker;
};
