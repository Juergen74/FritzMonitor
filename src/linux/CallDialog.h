#pragma once

#include <QDialog>
#include <QString>
#include <QTimer>

#include <functional>
#include <stop_token>
#include <thread>

class QLabel;
class QLineEdit;
class QPushButton;
class QSettings;

// The confirmation popup for a call through the FRITZ!Box dial helper, opened
// by a tel: link or by "Call..." in the tray menu. Nothing is dialed until
// Call is clicked. Then the box rings the phone chosen in "Dialing..." and
// dials the number once it is picked up; Hang Up cancels that.
//
// Box and keyring calls run on one worker thread, one at a time.
class CallDialog : public QDialog
{
public:
    // Names for a cleaned number ("A / B"), or empty when no contact has it.
    using NameLookup = std::function<QString(const QString& number)>;

    CallDialog(QSettings& settings, NameLookup lookupName, QWidget* parent = nullptr);
    ~CallDialog() override;

    // Called when the user wants to set up dialing ("Set Up Dialing...").
    void setOpenDialing(std::function<void()> open);

    // Shows the popup for a tel: link or a number; an empty text lets the
    // user type one. While a call is being started, only raises the popup.
    void present(const QString& number);

    // Stops the running task and waits for it; used when FritzMonitor quits.
    void stopWorker();

    void reject() override;

private:
    enum class State { NotSetUp, Ask, Starting, Ringing, HangingUp, Connected, Done };

    void setState(State state);
    void updateQuestion();
    void call();
    void hangUp();
    void stopWatch();
    void run(std::function<void(std::stop_token)> task);
    void finish(std::function<void()> update); // From the worker thread.
    void report(const QString& text);          // From the worker thread.
    QString phone() const;

    QSettings& settings;
    NameLookup lookupName;
    std::function<void()> openDialing;
    QLabel* question;
    QLineEdit* numberField;
    QLabel* status;
    QPushButton* callButton;
    QPushButton* setUpButton;
    QPushButton* hangUpButton;
    QPushButton* closeButton;
    QTimer autoClose;
    State state = State::Ask;
    QString ringingPhone;
    std::jthread worker;
    // Follows the started call on the FRITZ!Box call monitor (port 1012) to
    // see when it is answered and when it ends.
    std::jthread callWatch;
};
