#include "CredentialStore.h"
#include "FritzBox.h"
#include "FritzBoxSetup.h"
#include "Localization.h"
#include "CallDialog.h"
#include "CallPresentation.h"
#include "ConnectionMonitor.h"
#include "ContactsService.h"
#include "DialingDialog.h"
#include "PhoneTrayIcon.h"
#include "SingleInstance.h"
#include "TrayHost.h"
#include "VCardContacts.h"

#include <QAction>
#include <QApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QIcon>
#include <QLabel>
#include <QLibraryInfo>
#include <QLocale>
#include <QLineEdit>
#include <QMenu>
#include <QMetaObject>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QSystemTrayIcon>
#include <QTimer>
#include <QTranslator>

#include <cstdlib>
#include <iostream>
#include <stop_token>
#include <thread>

namespace
{
QString tr(const char *text)
{
    return QString::fromUtf8(Localization::tr(text));
}

// Follows the desktop's language list (LANGUAGE, LC_MESSAGES, LANG) and falls
// back to English when FritzMonitor has no translation for it.
void selectLanguage(QApplication &app)
{
    std::vector<std::string> preferred;
    for (const auto &tag : QLocale::system().uiLanguages())
        preferred.push_back(tag.toStdString());
    const auto language = QString::fromStdString(Localization::selectLanguage(preferred));
    if (language == QLatin1String("en"))
        return;

    // Qt's own texts, such as standard dialog buttons, come from qtbase's
    // catalog (Debian/Mint package qt6-translations-l10n) when it is installed.
    auto *qtTranslator = new QTranslator(&app);
    if (qtTranslator->load(QLocale(language), QStringLiteral("qtbase"), QStringLiteral("_"),
                           QLibraryInfo::path(QLibraryInfo::TranslationsPath)))
        QApplication::installTranslator(qtTranslator);
    else
        delete qtTranslator;
}

QString loadContacts(const QString &path, VCardContacts &contacts, const QString &savePath = {})
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return tr("Could not open the contacts file: %1").arg(file.errorString());

    constexpr qint64 maxBytes = 16 * 1024 * 1024;
    const auto data = file.read(maxBytes + 1);
    if (file.error() != QFileDevice::NoError)
        return tr("Could not read the contacts file: %1").arg(file.errorString());
    if (data.size() > maxBytes)
        return tr("The contacts file exceeds the 16 MiB import limit.");

    auto imported = VCardContacts::parse({data.constData(), static_cast<std::size_t>(data.size())});
    if (imported.empty())
        return tr("No contacts with a name and a supported phone number were found.");

    if (!savePath.isEmpty()) {
        if (!QDir().mkpath(QFileInfo(savePath).absolutePath()))
            return tr("Could not create the FritzMonitor contacts storage directory.");

        QSaveFile storedContacts(savePath);
        if (!storedContacts.open(QIODevice::WriteOnly) ||
            !storedContacts.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) ||
            storedContacts.write(data) != data.size() ||
            !storedContacts.commit()) {
            return tr("Could not save the private contacts copy: %1").arg(storedContacts.errorString());
        }
    }

    contacts = std::move(imported);
    return {};
}
}

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("FritzMonitor"));
    QApplication::setApplicationVersion(QStringLiteral(FRITZMONITOR_VERSION));
    app.setQuitOnLastWindowClosed(false);
    selectLanguage(app);

    // One FritzMonitor per session: a second start (a tel: link, or the menu
    // entry while it already runs) hands its number over and quits, before it
    // waits for the tray or registers a second SIP phone.
    const auto requestedNumber = startupNumber(QApplication::arguments());
    DialService dialService;
    const auto bus = QDBusConnection::sessionBus();
    if (claimInstance(bus, dialService) == InstanceRole::Secondary) {
        if (requestedNumber.isEmpty()) {
            qInfo("FritzMonitor is already running.");
            return EXIT_SUCCESS;
        }
        if (const auto error = forwardDial(bus, requestedNumber); !error.isEmpty()) {
            qCritical().noquote() << "FritzMonitor: Could not hand the number to the running instance:" << error;
            return EXIT_FAILURE;
        }
        return EXIT_SUCCESS;
    }

    const auto desktops = qEnvironmentVariable("XDG_CURRENT_DESKTOP").split(QLatin1Char(':'));
    const bool cinnamon = desktops.contains(QStringLiteral("X-Cinnamon"), Qt::CaseInsensitive)
        || desktops.contains(QStringLiteral("Cinnamon"), Qt::CaseInsensitive);
    // Qt caches its choice of tray backend on the first availability check.
    if (cinnamon && !waitForStatusNotifierHost(10000))
        qWarning("FritzMonitor: Symbolic tray host did not become available; trying the legacy tray.");

    if (!QSystemTrayIcon::isSystemTrayAvailable()) {
        qCritical("FritzMonitor: No system tray is available.");
        return EXIT_FAILURE;
    }

    if (!QSvgRenderer(QStringLiteral(":/icons/phone.svg")).isValid()) {
        qCritical("FritzMonitor: Could not load the bundled tray icon.");
        return EXIT_FAILURE;
    }

    const bool mintIconAvailable = !QStandardPaths::locate(
        QStandardPaths::GenericDataLocation,
        QStringLiteral("icons/hicolor/scalable/actions/xsi-call-start-symbolic.svg")).isEmpty();
    const bool ownSymbolicIconAvailable = !QStandardPaths::locate(
        QStandardPaths::GenericDataLocation,
        QStringLiteral("icons/hicolor/scalable/status/fritzmonitor-phone-symbolic.svg")).isEmpty();
    QString trayIconName;
    if (cinnamon && mintIconAvailable)
        trayIconName = QStringLiteral("xsi-call-start-symbolic");
    else if (cinnamon && ownSymbolicIconAvailable)
        trayIconName = QStringLiteral("fritzmonitor-phone-symbolic");
    const QIcon icon(new PhoneTrayIcon(trayIconName));

    QMenu menu;
    menu.addAction(QStringLiteral("FritzMonitor %1").arg(QApplication::applicationVersion()))->setEnabled(false);
    menu.addSeparator();
    auto *boxStatus = menu.addAction(tr("FRITZ!Box: Checking..."));
    boxStatus->setEnabled(false);
    auto *sipStatus = menu.addAction(tr("SIP: Not registered"));
    sipStatus->setEnabled(false);
    menu.addSeparator();
    auto *setupAction = menu.addAction(tr("Set Up FritzMonitor..."));
    setupAction->setVisible(false);
    auto *contactsAppStatus = menu.addAction(tr("Contacts: from the Contacts app"));
    contactsAppStatus->setEnabled(false);
    contactsAppStatus->setVisible(false);
    auto *importContacts = menu.addAction(tr("Import Contacts (.vcf)..."));
    auto *contactsMenu = menu.addMenu(tr("Contacts"));
    auto *replaceContacts = contactsMenu->addAction(tr("Replace Contacts (.vcf)..."));
    auto *forgetContacts = contactsMenu->addAction(tr("Forget Imported Contacts..."));
    auto *callNumber = menu.addAction(tr("Call..."));
    auto *dialing = menu.addAction(tr("Dialing..."));
    auto *testNotification = menu.addAction(tr("Send test notification"));
    auto *quit = menu.addAction(tr("Quit"));

    QDialog setupDialog;
    setupDialog.setWindowTitle(tr("Set Up FritzMonitor"));
    auto *form = new QFormLayout(&setupDialog);
    auto *description = new QLabel(tr("Enter your FRITZ!Box username and password to configure the FritzMonitor IP phone."));
    description->setWordWrap(true);
    form->addRow(description);
    auto *usernameField = new QLineEdit;
    form->addRow(tr("FRITZ!Box username"), usernameField);
    auto *passwordField = new QLineEdit;
    passwordField->setEchoMode(QLineEdit::Password);
    form->addRow(tr("FRITZ!Box password"), passwordField);
    auto *setupStatus = new QLabel;
    setupStatus->setWordWrap(true);
    setupStatus->setTextFormat(Qt::PlainText);
    form->addRow(setupStatus);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    auto *configure = buttons->addButton(tr("Configure"), QDialogButtonBox::AcceptRole);
    configure->setDefault(true);
    buttons->button(QDialogButtonBox::Close)->setAutoDefault(false);
    form->addRow(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &setupDialog, &QDialog::reject);
    QObject::connect(&setupDialog, &QDialog::finished, passwordField, &QLineEdit::clear);
    const auto setDetectedUsername = [=](const QString &username) {
        // Prefilled but editable: the last user on the box may lack the rights.
        if (!username.isEmpty())
            usernameField->setText(username);
    };
    const auto showSetup = [&] {
        setupDialog.show();
        setupDialog.raise();
        setupDialog.activateWindow();
        if (usernameField->text().isEmpty())
            usernameField->setFocus();
        else
            passwordField->setFocus();
    };
    QObject::connect(setupAction, &QAction::triggered, &setupDialog, showSetup);

    QSystemTrayIcon tray(icon);
    tray.setToolTip(QApplication::applicationName());
    tray.setContextMenu(&menu);

    QSettings settings(QSettings::IniFormat, QSettings::UserScope,
                       QStringLiteral("FritzMonitor"), QStringLiteral("FritzMonitor"));
    const auto dataDirectory = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    const auto storedPath = dataDirectory.isEmpty() ? QString{}
        : QDir(dataDirectory).filePath(QStringLiteral("contacts.vcf"));
    VCardContacts contacts;

    DialingDialog dialingDialog(settings);
    QObject::connect(dialing, &QAction::triggered, &dialingDialog, [&] { dialingDialog.present(); });

    if (!storedPath.isEmpty()) {
        if (QFileInfo::exists(storedPath)) {
            const auto error = loadContacts(storedPath, contacts);
            if (!error.isEmpty())
                qWarning().noquote() << error;
        }
    } else {
        qWarning().noquote() << tr("The FritzMonitor data directory is unavailable.");
    }

    // While the Contacts app's service is there, its names are the only source
    // and the imported copy is left alone (not used, not offered for changes).
    ContactsService contactsApp;
    const auto updateContactsMenu = [&] {
        const bool fromApp = contactsApp.isAvailable();
        const bool hasCopy = !storedPath.isEmpty() && QFileInfo::exists(storedPath);
        contactsAppStatus->setVisible(fromApp);
        importContacts->setVisible(!fromApp && !hasCopy);
        contactsMenu->menuAction()->setVisible(!fromApp && hasCopy);
    };
    updateContactsMenu();
    QObject::connect(&contactsApp, &ContactsService::availabilityChanged, &tray, updateContactsMenu);
    contactsApp.start();

    const auto pickContacts = [&](const QString &title) {
        if (storedPath.isEmpty()) {
            QMessageBox::warning(nullptr, title, tr("The FritzMonitor data directory is unavailable."));
            return;
        }
        const auto path = QFileDialog::getOpenFileName(nullptr, title, {}, tr("vCard files (*.vcf *.VCF)"));
        if (path.isEmpty())
            return;

        const auto error = loadContacts(path, contacts, storedPath);
        if (!error.isEmpty()) {
            QMessageBox::warning(nullptr, tr("Could Not Import Contacts"), error);
            return;
        }

        updateContactsMenu();
    };
    QObject::connect(importContacts, &QAction::triggered, &tray, [&] {
        pickContacts(tr("Import Contacts"));
    });
    QObject::connect(replaceContacts, &QAction::triggered, &tray, [&] {
        pickContacts(tr("Replace Contacts"));
    });
    QObject::connect(forgetContacts, &QAction::triggered, &tray, [&] {
        if (QMessageBox::question(nullptr, tr("Forget Imported Contacts"),
                                  tr("Delete FritzMonitor's private contacts copy? The original export will not be deleted."),
                                  QMessageBox::Yes | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Yes)
            return;

        QFile copy(storedPath);
        if (copy.exists() && !copy.remove()) {
            QMessageBox::warning(nullptr, tr("Could Not Forget Contacts"),
                                 tr("Could not delete the private contacts copy: %1").arg(copy.errorString()));
            return;
        }
        contacts = {};
        updateContactsMenu();
    });

    // The number of the call whose notification was shown last, so clicking it
    // can open that contact in the Contacts app.
    QString notifiedCaller;
    const auto notify = [&tray, &notifiedCaller](const QString &title, const QString &message,
                                                const QString &caller = {}) {
        if (!QSystemTrayIcon::supportsMessages()) {
            qWarning("FritzMonitor: Tray notifications are not supported in this session.");
            return;
        }
        notifiedCaller = caller;
        // With an icon of its own, the message does not turn the tray icon into
        // the desktop's information sign meanwhile.
        tray.showMessage(title, message, tray.icon());
    };
    QObject::connect(&tray, &QSystemTrayIcon::messageClicked, &contactsApp, [&] {
        contactsApp.showContact(notifiedCaller);
    });
    // Calls from tel: links and "Call...": names as for incoming calls.
    CallDialog callDialog(settings, [&](const QString &number) {
        return QString::fromStdString(callerName(contactsApp, contacts, number.toStdString()));
    });
    callDialog.setOpenDialing([&] { dialingDialog.present(); });
    QObject::connect(callNumber, &QAction::triggered, &callDialog, [&] { callDialog.present({}); });
    QObject::connect(&dialService, &DialService::dialRequested, &callDialog,
                     [&](const QString &number) { callDialog.present(number); });
    if (!requestedNumber.isEmpty())
        QTimer::singleShot(0, &callDialog, [&] { callDialog.present(requestedNumber); });

    QObject::connect(testNotification, &QAction::triggered, &tray, [notify] {
        notify(QApplication::applicationName(),
               tr("This is a test notification."));
    });
    QObject::connect(quit, &QAction::triggered, &app, &QApplication::quit);
    tray.show();

    std::jthread monitorWorker;
    std::jthread setupWorker;
    int generation = 0;
    SetupPrompt setupPrompt;
    bool configuring = false;
    const auto registerPhone = [&] {
        const int runGeneration = ++generation;
        setupAction->setVisible(false);
        monitorWorker = std::jthread([&, runGeneration](std::stop_token stop) {
            ConnectionMonitor monitor(
                [&, runGeneration](const MonitorStatus &status) {
                    QMetaObject::invokeMethod(&tray, [&, runGeneration, status] {
                        if (runGeneration != generation || configuring)
                            return;
                        if (status.state == MonitorState::Checking)
                            return;
                        const bool showSetupPrompt = setupPrompt.update(status.state);
                        const bool found = status.state != MonitorState::NotDetected;
                        if (!status.ip.empty() || !found)
                            boxStatus->setText(found
                                ? tr("FRITZ!Box: Detected (%1)").arg(QString::fromStdString(status.ip))
                                : tr("FRITZ!Box: Not detected"));
                        switch (status.state) {
                        case MonitorState::NotDetected:
                            sipStatus->setText(tr("SIP: Not registered"));
                            // Setup may stay open; it reports a missing box itself.
                            setupAction->setVisible(false);
                            break;
                        case MonitorState::PasswordMissing:
                            sipStatus->setText(tr("SIP: Not set up on this computer"));
                            if (!setupDialog.isVisible()) {
                                setDetectedUsername(QString::fromStdString(status.username));
                                setupStatus->setText(tr("Log in to the FRITZ!Box once to set up FritzMonitor on this computer."));
                            } else if (usernameField->text().isEmpty()) {
                                // The dialog opened before the box told us the user.
                                usernameField->setText(QString::fromStdString(status.username));
                                if (!status.username.empty() && usernameField->hasFocus())
                                    passwordField->setFocus();
                            }
                            setupAction->setVisible(true);
                            if (showSetupPrompt)
                                showSetup();
                            break;
                        case MonitorState::KeyringFailed:
                            sipStatus->setText(tr("SIP: Keyring locked or not available"));
                            setupAction->setVisible(true);
                            break;
                        case MonitorState::Registering:
                            sipStatus->setText(tr("SIP: Registering..."));
                            break;
                        case MonitorState::Registered:
                            sipStatus->setText(tr("SIP: Registered"));
                            setupAction->setVisible(false);
                            setupDialog.hide();
                            break;
                        case MonitorState::ChallengeTimeoutRetry:
                            sipStatus->setText(tr("SIP: No response; retrying..."));
                            break;
                        case MonitorState::RegistrationRejected:
                        case MonitorState::ChallengeTimeoutSetup:
                            sipStatus->setText(status.state == MonitorState::RegistrationRejected
                                ? tr("SIP: Registration rejected")
                                : tr("SIP: No response; setup may be needed"));
                            if (!setupDialog.isVisible()) {
                                setDetectedUsername(QString::fromStdString(status.username));
                                setupStatus->setText(status.state == MonitorState::RegistrationRejected
                                    ? tr("SIP registration was rejected. Check or configure the FritzMonitor IP phone.")
                                    : tr("The FRITZ!Box did not answer SIP registration. The FritzMonitor IP phone may need to be configured."));
                            }
                            setupAction->setVisible(true);
                            if (showSetupPrompt)
                                showSetup();
                            break;
                        case MonitorState::NetworkError:
                        case MonitorState::ProtocolError:
                            sipStatus->setText(status.state == MonitorState::NetworkError
                                ? tr("SIP: Network error; retrying...")
                                : tr("SIP: Protocol error; retrying..."));
                            break;
                        case MonitorState::Checking:
                            break;
                        }
                    }, Qt::QueuedConnection);
                },
                [&, runGeneration](const CallInfo &call) {
                    QMetaObject::invokeMethod(&tray, [&, runGeneration, call] {
                        if (runGeneration != generation)
                            return;
                        const auto name = callerName(contactsApp, contacts, call.caller);
                        notify(tr("Incoming call"),
                               QString::fromStdString(CallPresentation::message(call, name)),
                               name.empty() ? QString{} : QString::fromStdString(call.caller));
                    }, Qt::QueuedConnection);
                },
                CredentialStore::loadPhonePassword);
            monitor.run(stop);
        });
    };

    QObject::connect(configure, &QPushButton::clicked, &setupDialog, [&] {
        auto username = usernameField->text().trimmed().toStdString();
        auto password = passwordField->text().toStdString();
        if (username.empty() || password.empty()) {
            setupStatus->setText(tr("Enter your FRITZ!Box username and password."));
            return;
        }

        passwordField->clear();
        usernameField->setEnabled(false);
        passwordField->setEnabled(false);
        configure->setEnabled(false);
        quit->setEnabled(false);
        setupStatus->setText(tr("Starting setup..."));
        buttons->button(QDialogButtonBox::Close)->setText(tr("Hide"));
        configuring = true;
        ++generation;
        monitorWorker.request_stop();
        if (setupWorker.joinable())
            setupWorker.join();
        setupWorker = std::jthread([&, username = std::move(username), password = std::move(password)]() mutable {
            monitorWorker.join();
            FritzBox box;
            FritzBoxSetup setup(box);
            setup.setStatusCallback([&](const std::string &message) {
                QMetaObject::invokeMethod(&setupDialog, [setupStatus, text = QString::fromStdString(message)] {
                    setupStatus->setText(text);
                }, Qt::QueuedConnection);
            });
            setup.setPhonePasswordSaver([](const std::string &phonePassword) {
                std::string detail;
                if (CredentialStore::savePhonePassword(phonePassword, &detail) == CredentialStore::Status::Ok)
                    return true;
                std::cerr << "Keyring: " << detail << '\n';
                return false;
            });
            const bool success = setup.initialize(username, password);
            password.clear();
            QMetaObject::invokeMethod(&setupDialog, [&, success] {
                usernameField->setEnabled(true);
                passwordField->setEnabled(true);
                configure->setEnabled(true);
                quit->setEnabled(true);
                configuring = false;
                buttons->button(QDialogButtonBox::Close)->setText(tr("Close"));
                if (success) {
                    setupDialog.accept();
                }
                registerPhone();
            }, Qt::QueuedConnection);
        });
    });

    registerPhone();
    const int result = app.exec();
    callDialog.stopWorker();
    dialingDialog.stopWorker();
    ++generation;
    if (!configuring)
        monitorWorker.request_stop();
    if (setupWorker.joinable())
        setupWorker.join();
    if (monitorWorker.joinable())
        monitorWorker.join();
    return result;
}
