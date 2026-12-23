#include "DialingDialog.h"

#include "CredentialStore.h"
#include "FritzBox.h"
#include "FritzBoxDialer.h"
#include "FritzBoxSetup.h"
#include "Localization.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMetaObject>
#include <QPointer>
#include <QPushButton>
#include <QSettings>

#include <chrono>
#include <optional>

namespace
{
// Not named tr(): inside DialingDialog that name means QObject::tr().
QString localized(const char* english)
{
    return QString::fromUtf8(Localization::tr(english));
}

QString text(const std::string& value)
{
    return QString::fromStdString(value);
}

QString keyringError(const std::string& detail)
{
    return localized("Could not use the keyring: %1").arg(text(detail));
}

// The login to use: the typed one, or the stored one when no password was
// typed and the user name matches. Runs on the worker thread.
struct LoginChoice
{
    std::optional<CredentialStore::Login> login;
    QString error;
};

LoginChoice chooseLogin(const std::string& username, const std::string& password)
{
    if (!password.empty())
    {
        if (username.empty())
            return {std::nullopt, localized("Enter your FRITZ!Box username and password.")};
        return {CredentialStore::Login{username, password}, {}};
    }

    const auto stored = CredentialStore::load();
    if (stored.status == CredentialStore::Status::Failed)
        return {std::nullopt, keyringError(stored.detail)};
    if (stored.status == CredentialStore::Status::Ok &&
        (username.empty() || username == stored.login.username))
        return {stored.login, {}};
    return {std::nullopt, localized("Enter your FRITZ!Box password.")};
}
}

QString DialingDialog::phoneKey()
{
    return QStringLiteral("dialing/phone");
}

DialingDialog::DialingDialog(QSettings& settings, QWidget* parent)
    : QDialog(parent), settings(settings)
{
    setWindowTitle(localized("Dialing"));
    auto* form = new QFormLayout(this);

    auto* description = new QLabel(localized(
        "FritzMonitor can start calls through the FRITZ!Box dial helper: pick up the phone "
        "chosen here and the FRITZ!Box dials the number. Your FRITZ!Box login is kept in the "
        "system keyring."));
    description->setWordWrap(true);
    form->addRow(description);

    usernameField = new QLineEdit;
    form->addRow(localized("FRITZ!Box username"), usernameField);
    passwordField = new QLineEdit;
    passwordField->setEchoMode(QLineEdit::Password);
    form->addRow(localized("FRITZ!Box password"), passwordField);

    auto* phoneRow = new QHBoxLayout;
    phoneBox = new QComboBox;
    phoneBox->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    phoneBox->setMinimumContentsLength(20);
    phoneRow->addWidget(phoneBox, 1);
    loadButton = new QPushButton(localized("Load Phones"));
    loadButton->setAutoDefault(false);
    phoneRow->addWidget(loadButton);
    form->addRow(localized("Phone for dialing"), phoneRow);

    status = new QLabel;
    status->setWordWrap(true);
    status->setTextFormat(Qt::PlainText);
    form->addRow(status);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    offButton = buttons->addButton(localized("Turn Off Dialing"), QDialogButtonBox::DestructiveRole);
    saveButton = buttons->addButton(localized("Save"), QDialogButtonBox::AcceptRole);
    saveButton->setDefault(true);
    for (auto* button : {offButton, buttons->button(QDialogButtonBox::Close)})
        button->setAutoDefault(false);
    form->addRow(buttons);

    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(this, &QDialog::finished, passwordField, &QLineEdit::clear);
    connect(loadButton, &QPushButton::clicked, this, [this] { loadPhones(); });
    connect(saveButton, &QPushButton::clicked, this, [this] { save(); });
    connect(offButton, &QPushButton::clicked, this, [this] { turnOff(); });
    connect(phoneBox, &QComboBox::currentIndexChanged, this, [this] { updateButtons(); });
    updateButtons();
}

DialingDialog::~DialingDialog()
{
    stopWorker();
}

void DialingDialog::stopWorker()
{
    worker.request_stop();
    if (worker.joinable())
        worker.join();
}

void DialingDialog::present()
{
    const bool wasVisible = isVisible();
    show();
    raise();
    activateWindow();
    if (wasVisible || busy)
        return;

    // Fresh start each time: what is stored, then the box's phones.
    phoneBox->clear();
    passwordField->clear();
    passwordField->setPlaceholderText({});
    loginStored = false;
    setStatus(localized("Loading..."));
    run([this](std::stop_token stop) {
        const auto stored = CredentialStore::load();
        std::string username = stored.login.username;
        if (stored.status != CredentialStore::Status::Ok)
        {
            FritzBox box;
            if (box.isDetected())
                username = FritzBoxSetup::getDefaultUsername(box.getIp(), 80, stop, std::chrono::seconds(2))
                               .value_or("");
        }
        finish([this, stored, username] {
            loginStored = stored.status == CredentialStore::Status::Ok;
            usernameField->setText(text(username));
            passwordField->setPlaceholderText(loginStored ? localized("Stored in the keyring") : QString{});
            if (stored.status == CredentialStore::Status::Failed)
                setStatus(keyringError(stored.detail));
            else if (loginStored)
                loadPhones();
            else
            {
                setStatus(localized("Enter your FRITZ!Box login and load the phones."));
                (usernameField->text().isEmpty() ? usernameField : passwordField)->setFocus();
            }
        });
    });
}

// ============================================================
// Worker plumbing
// ============================================================

void DialingDialog::run(std::function<void(std::stop_token)> task)
{
    if (worker.joinable())
        worker.join(); // The last task has finished: busy was false.
    setBusy(true);
    worker = std::jthread([task = std::move(task)](std::stop_token stop) { task(stop); });
}

void DialingDialog::finish(std::function<void()> update)
{
    QMetaObject::invokeMethod(this, [this, update = std::move(update)] {
        setBusy(false);
        update();
    }, Qt::QueuedConnection);
}

void DialingDialog::report(const QString& message)
{
    QMetaObject::invokeMethod(this, [this, message] { setStatus(message); }, Qt::QueuedConnection);
}

void DialingDialog::setBusy(bool value)
{
    busy = value;
    usernameField->setEnabled(!busy);
    passwordField->setEnabled(!busy);
    phoneBox->setEnabled(!busy);
    updateButtons();
}

void DialingDialog::setStatus(const QString& message)
{
    status->setText(message);
}

void DialingDialog::updateButtons()
{
    const bool phoneChosen = phoneBox->currentIndex() >= 0;
    const bool on = !settings.value(phoneKey()).toString().isEmpty() || loginStored;
    loadButton->setEnabled(!busy);
    saveButton->setEnabled(!busy && phoneChosen);
    offButton->setEnabled(!busy && on);
    offButton->setVisible(on);
}

// ============================================================
// Actions
// ============================================================

void DialingDialog::showPhones(const std::vector<std::string>& phones, const std::string& current)
{
    const auto saved = settings.value(phoneKey()).toString();
    phoneBox->clear();
    for (const auto& phone : phones)
        phoneBox->addItem(text(phone));

    int index = phoneBox->findText(saved);
    if (index < 0)
        index = phoneBox->findText(text(current));
    if (index < 0 && phoneBox->count() > 0)
        index = 0;
    phoneBox->setCurrentIndex(index);

    if (phones.empty())
        setStatus(localized("The FRITZ!Box lists no phone that the dial helper can ring."));
    else if (!saved.isEmpty() && phoneBox->findText(saved) < 0)
        setStatus(localized("The saved phone \"%1\" is no longer on the FRITZ!Box. Pick another one.").arg(saved));
    else if (!saved.isEmpty())
        setStatus(localized("Dialing is on."));
    else
        setStatus(localized("Pick the phone for dialing, then save."));
    updateButtons();
}

void DialingDialog::loadPhones()
{
    const auto username = usernameField->text().trimmed().toStdString();
    const auto password = passwordField->text().toStdString();
    setStatus(localized("Loading the phones from the FRITZ!Box..."));
    run([this, username, password](std::stop_token) {
        const auto choice = chooseLogin(username, password);
        if (!choice.login)
        {
            finish([this, error = choice.error] { setStatus(error); });
            return;
        }

        FritzBox box;
        FritzBoxDialer dialer(box);
        dialer.setCredentials(choice.login->username, choice.login->password);
        dialer.setStatusCallback([this](const std::string& message) { report(text(message)); });
        const auto list = dialer.listPhones();
        // The phone the box's dial helper rings now, as a sensible default.
        const std::string current = list.result.ok() ? dialer.currentPhone() : std::string{};
        finish([this, list, current] {
            if (!list.result.ok())
            {
                phoneBox->clear();
                setStatus(text(FritzBoxDialer::describe(list.result.error)));
                updateButtons();
                return;
            }
            showPhones(list.phones, current);
        });
    });
}

void DialingDialog::save()
{
    const auto phone = phoneBox->currentText().toStdString();
    const auto username = usernameField->text().trimmed().toStdString();
    const auto password = passwordField->text().toStdString();
    setStatus(localized("Setting the phone on the FRITZ!Box..."));
    run([this, phone, username, password](std::stop_token) {
        const auto choice = chooseLogin(username, password);
        if (!choice.login)
        {
            finish([this, error = choice.error] { setStatus(error); });
            return;
        }

        // Setting the phone checks the login, and the box may ask for its
        // confirmation now instead of on the first call.
        FritzBox box;
        FritzBoxDialer dialer(box);
        dialer.setCredentials(choice.login->username, choice.login->password);
        dialer.setStatusCallback([this](const std::string& message) { report(text(message)); });
        const auto result = dialer.usePhone(phone);
        if (!result.ok())
        {
            finish([this, error = result.error] { setStatus(text(FritzBoxDialer::describe(error))); });
            return;
        }

        std::string detail;
        const auto stored = CredentialStore::save(*choice.login, &detail);
        finish([this, phone, stored, detail, username = choice.login->username] {
            if (stored != CredentialStore::Status::Ok)
            {
                setStatus(keyringError(detail));
                return;
            }
            settings.setValue(phoneKey(), text(phone));
            settings.sync();
            loginStored = true;
            usernameField->setText(text(username));
            passwordField->clear();
            passwordField->setPlaceholderText(localized("Stored in the keyring"));
            setStatus(localized("Dialing is on. Calls go through \"%1\".").arg(text(phone)));
            updateButtons();
        });
    });
}

void DialingDialog::turnOff()
{
    if (QMessageBox::question(this, localized("Turn Off Dialing"),
                              localized("Turn off dialing and remove the FRITZ!Box login from the keyring?"),
                              QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
        return;

    setStatus(localized("Removing the login from the keyring..."));
    run([this](std::stop_token) {
        std::string detail;
        const auto removed = CredentialStore::remove(&detail);
        finish([this, removed, detail] {
            if (removed != CredentialStore::Status::Ok)
            {
                setStatus(keyringError(detail));
                return;
            }
            settings.remove(phoneKey());
            settings.sync();
            loginStored = false;
            passwordField->clear();
            passwordField->setPlaceholderText({});
            setStatus(localized("Dialing is off. The FRITZ!Box login was removed from the keyring."));
            updateButtons();
        });
    });
}
