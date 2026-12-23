#include "CallDialog.h"

#include "CallMonitor.h"
#include "CredentialStore.h"
#include "DialingDialog.h"
#include "FritzBox.h"
#include "FritzBoxDialer.h"
#include "Localization.h"

#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QMetaObject>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>

#include <chrono>
#include <memory>

namespace
{
// Not named tr(): inside CallDialog that name means QObject::tr().
QString localized(const char* english)
{
    return QString::fromUtf8(Localization::tr(english));
}

QString text(const std::string& value)
{
    return QString::fromStdString(value);
}

QString cleaned(const QString& number)
{
    return text(FritzBoxDialer::cleanNumber(number.toStdString()));
}

// How long the popup stays after the box started ringing the phone.
constexpr auto AUTO_CLOSE_TIME = std::chrono::seconds(60);

// How long the popup stays after the call ended.
constexpr auto ENDED_CLOSE_TIME = std::chrono::seconds(10);
}

CallDialog::CallDialog(QSettings& settings, NameLookup lookupName, QWidget* parent)
    : QDialog(parent), settings(settings), lookupName(std::move(lookupName))
{
    setWindowTitle(localized("Call"));
    auto* layout = new QVBoxLayout(this);

    question = new QLabel;
    question->setWordWrap(true);
    question->setTextFormat(Qt::PlainText);
    layout->addWidget(question);

    numberField = new QLineEdit;
    numberField->setPlaceholderText(localized("Phone number"));
    numberField->setMinimumWidth(280);
    layout->addWidget(numberField);

    status = new QLabel;
    status->setWordWrap(true);
    status->setTextFormat(Qt::PlainText);
    layout->addWidget(status);

    auto* buttons = new QDialogButtonBox;
    setUpButton = buttons->addButton(localized("Set Up Dialing..."), QDialogButtonBox::ActionRole);
    hangUpButton = buttons->addButton(localized("Hang Up"), QDialogButtonBox::ActionRole);
    closeButton = buttons->addButton(localized("Cancel"), QDialogButtonBox::RejectRole);
    callButton = buttons->addButton(localized("Call"), QDialogButtonBox::AcceptRole);
    for (auto* button : {setUpButton, hangUpButton, closeButton, callButton})
        button->setAutoDefault(false);
    layout->addWidget(buttons);

    autoClose.setSingleShot(true);
    autoClose.setInterval(AUTO_CLOSE_TIME);
    connect(&autoClose, &QTimer::timeout, this, [this] { reject(); });

    connect(closeButton, &QPushButton::clicked, this, &CallDialog::reject);
    connect(callButton, &QPushButton::clicked, this, [this] { call(); });
    connect(hangUpButton, &QPushButton::clicked, this, [this] { hangUp(); });
    connect(setUpButton, &QPushButton::clicked, this, [this] {
        reject();
        if (openDialing)
            openDialing();
    });
    connect(numberField, &QLineEdit::textChanged, this, [this] { updateQuestion(); });
    connect(numberField, &QLineEdit::returnPressed, this, [this] {
        if (callButton->isVisible() && callButton->isEnabled())
            call();
    });
}

CallDialog::~CallDialog()
{
    stopWorker();
}

void CallDialog::stopWatch()
{
    callWatch.request_stop();
    if (callWatch.joinable())
        callWatch.join();
}

void CallDialog::setOpenDialing(std::function<void()> open)
{
    openDialing = std::move(open);
}

void CallDialog::stopWorker()
{
    stopWatch();
    worker.request_stop();
    if (worker.joinable())
        worker.join();
}

QString CallDialog::phone() const
{
    return settings.value(DialingDialog::phoneKey()).toString();
}

void CallDialog::present(const QString& number)
{
    const bool callRunning = state == State::Starting || state == State::HangingUp;
    if (!callRunning) {
        stopWatch();
        const auto clean = cleaned(number);
        numberField->setText(clean.isEmpty() ? number.trimmed() : clean);
        status->clear();
        setState(phone().isEmpty() ? State::NotSetUp : State::Ask);
    }
    show();
    raise();
    activateWindow();
    if (state == State::Ask)
        numberField->setFocus();
}

void CallDialog::reject()
{
    // Closed while the box is still setting up the call: the worker hangs
    // up once the box has started it, so nothing rings after "Cancel".
    if (state == State::Starting)
        worker.request_stop();
    stopWatch();
    autoClose.stop();
    QDialog::reject();
}

// ============================================================
// States
// ============================================================

void CallDialog::setState(State value)
{
    state = value;
    const bool ask = state == State::Ask;
    const bool notSetUp = state == State::NotSetUp;
    numberField->setVisible(!notSetUp);
    numberField->setReadOnly(!ask);
    callButton->setVisible(ask);
    setUpButton->setVisible(notSetUp);
    // Shown but greyed out once the call is answered: the dial helper
    // cannot end a connected call.
    hangUpButton->setVisible(state == State::Ringing || state == State::HangingUp ||
                             state == State::Connected);
    hangUpButton->setEnabled(state == State::Ringing);
    closeButton->setText(ask || notSetUp ? localized("Cancel") : localized("Close"));
    callButton->setDefault(ask);
    setUpButton->setDefault(notSetUp);
    if (state == State::Ringing) {
        autoClose.start(AUTO_CLOSE_TIME);
    } else if (state == State::Connected) {
        autoClose.stop(); // Stays until the call ends.
    } else if (state != State::HangingUp && state != State::Done) {
        autoClose.stop();
    }
    updateQuestion();
}

void CallDialog::updateQuestion()
{
    if (state == State::NotSetUp) {
        question->setText(localized("Dialing is not set up yet. Set it up to call through the FRITZ!Box."));
        return;
    }

    const auto typed = numberField->text().trimmed();
    const auto number = cleaned(typed);
    if (state == State::Ask) {
        callButton->setEnabled(!number.isEmpty());
        if (typed.isEmpty()) {
            question->setText(localized("Enter a phone number."));
            return;
        }
        if (number.isEmpty()) {
            question->setText(text(FritzBoxDialer::describe(FritzBoxDialer::Error::InvalidNumber)));
            return;
        }
    }

    const auto name = number.isEmpty() || !lookupName ? QString{} : lookupName(number);
    const auto who = name.isEmpty() ? number : QStringLiteral("%1 (%2)").arg(name, number);
    question->setText(localized("Call %1 on \"%2\"?").arg(who, phone()));
}

// ============================================================
// Worker
// ============================================================

void CallDialog::run(std::function<void(std::stop_token)> task)
{
    if (worker.joinable())
        worker.join(); // The last task has finished: no call was running.
    worker = std::jthread([task = std::move(task)](std::stop_token stop) { task(stop); });
}

void CallDialog::finish(std::function<void()> update)
{
    QMetaObject::invokeMethod(this, std::move(update), Qt::QueuedConnection);
}

void CallDialog::report(const QString& message)
{
    QMetaObject::invokeMethod(this, [this, message] { status->setText(message); }, Qt::QueuedConnection);
}

void CallDialog::call()
{
    const auto number = cleaned(numberField->text());
    const auto ringPhone = phone();
    if (number.isEmpty() || state != State::Ask)
        return;
    if (ringPhone.isEmpty()) {
        setState(State::NotSetUp);
        return;
    }

    numberField->setText(number);
    stopWatch();
    ringingPhone = ringPhone;
    setState(State::Starting);
    status->setText(localized("Starting the call..."));
    run([this, number = number.toStdString(), ringPhone = ringPhone.toStdString()](std::stop_token stop) {
        const auto stored = CredentialStore::load();
        if (stored.status != CredentialStore::Status::Ok) {
            finish([this, stored] {
                if (stored.status == CredentialStore::Status::NotFound) {
                    status->clear();
                    setState(State::NotSetUp);
                } else {
                    status->setText(localized("Could not use the keyring: %1").arg(text(stored.detail)));
                    setState(State::Ask);
                }
            });
            return;
        }

        FritzBox box;
        // Opened before dialing, so the box's report of the call is not missed.
        std::shared_ptr<CallMonitor> monitor;
        if (box.isDetected()) {
            monitor = std::make_shared<CallMonitor>(box.getIp());
            if (!monitor->connect())
                monitor.reset(); // The call monitor is off (#96*5* turns it on).
        }
        FritzBoxDialer dialer(box);
        dialer.setCredentials(stored.login.username, stored.login.password);
        dialer.setStatusCallback([this](const std::string& message) { report(text(message)); });
        const auto result = dialer.dial(number, ringPhone);
        if (result.ok() && stop.stop_requested()) {
            // Cancelled while the box was busy: take the call back.
            dialer.hangUp();
            finish([this] {
                status->clear();
                setState(State::Done);
            });
            return;
        }

        finish([this, result, number, monitor] {
            if (!result.ok()) {
                status->setText(text(FritzBoxDialer::describe(result.error)));
                setState(State::Ask);
                // A changed login or phone is fixed in "Dialing...".
                const auto error = result.error;
                if (error == FritzBoxDialer::Error::LoginRejected ||
                    error == FritzBoxDialer::Error::MissingLogin ||
                    error == FritzBoxDialer::Error::MissingRight ||
                    error == FritzBoxDialer::Error::PhoneUnknown)
                    setUpButton->setVisible(true);
                return;
            }
            auto started = localized(FritzBoxDialer::callStartedText(ringingPhone.toStdString()))
                               .arg(ringingPhone, text(number));
            if (!monitor) {
                // Without the call monitor FritzMonitor cannot tell when the
                // call is answered, and Hang Up no longer works then.
                started += QLatin1Char('\n') +
                           localized("Once the call is answered, hang up on your phone to end it.");
            }
            status->setText(started);
            setState(State::Ringing);
            if (monitor) {
                callWatch = std::jthread([this, monitor, number](std::stop_token stop) {
                    monitor->watch(stop, number, [this](CallMonitor::CallState callState) {
                        QMetaObject::invokeMethod(this, [this, callState] {
                            if (callState == CallMonitor::CallState::Answered) {
                                if (state == State::Ringing || state == State::HangingUp) {
                                    status->setText(localized(
                                        "The call is connected. Hang up on your phone to end it."));
                                    setState(State::Connected);
                                }
                            } else if (callState == CallMonitor::CallState::Ended) {
                                if (state != State::Ask && state != State::NotSetUp &&
                                    state != State::Starting) {
                                    status->setText(localized("The call has ended."));
                                    setState(State::Done);
                                    autoClose.start(ENDED_CLOSE_TIME);
                                }
                            }
                        }, Qt::QueuedConnection);
                    });
                });
            }
        });
    });
}

void CallDialog::hangUp()
{
    if (state != State::Ringing)
        return;
    setState(State::HangingUp);
    run([this](std::stop_token) {
        const auto stored = CredentialStore::load();
        FritzBoxDialer::Result result{FritzBoxDialer::Error::MissingLogin, "no stored login"};
        if (stored.status == CredentialStore::Status::Ok) {
            FritzBox box;
            FritzBoxDialer dialer(box);
            dialer.setCredentials(stored.login.username, stored.login.password);
            result = dialer.hangUp();
        }
        finish([this, result] {
            if (state != State::HangingUp)
                return; // The call monitor reported the call answered or ended meanwhile.
            status->setText(result.ok() ? localized("The call was hung up.")
                                        : text(FritzBoxDialer::describe(result.error)));
            setState(result.ok() ? State::Done : State::Ringing);
        });
    });
}
