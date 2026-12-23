#import <AppKit/AppKit.h>
#import <UserNotifications/UserNotifications.h>
#import <Contacts/Contacts.h>
#import <ServiceManagement/ServiceManagement.h>

#import "AppUpdater.h"

#include "FritzBox.h"
#include "CallPresentation.h"
#include "ConnectionMonitor.h"
#include "PhoneNumber.h"
#include "FritzBoxSetup.h"
#include "FritzBoxDialer.h"
#include "CallMonitor.h"
#include "CredentialStore.h"
#include "Localization.h"

#include <chrono>
#include <functional>
#include <iostream>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>
#include <vector>

// The active language's text for an English key (see core/Localization.cpp).
static NSString *L(const char *english)
{
    return [NSString stringWithUTF8String:Localization::tr(english)] ?: @"";
}

// L() with %1 replaced by the argument.
static NSString *LF(const char *english, NSString *argument)
{
    const std::string text = Localization::format(
        Localization::tr(english), {argument.UTF8String ?: ""});
    return [NSString stringWithUTF8String:text.c_str()] ?: @"";
}

// L() with %1 and %2 replaced by the arguments.
static NSString *LF2(const char *english, NSString *first, NSString *second)
{
    const std::string text = Localization::format(
        Localization::tr(english), {first.UTF8String ?: "", second.UTF8String ?: ""});
    return [NSString stringWithUTF8String:text.c_str()] ?: @"";
}

static NSString *NSFromStd(const std::string& text)
{
    return [NSString stringWithUTF8String:text.c_str()] ?: @"";
}

// Defaults key of the phone the dial helper rings. Dialing is on while it is
// set (the login is then in the keychain).
static NSString *const DialingPhoneKey = @"DialingPhone";


// How long the call window stays open after the box started a call.
static constexpr NSTimeInterval CallWindowCloseDelay = 60.0;

// How long the call window stays open after the call ended.
static constexpr NSTimeInterval CallEndedCloseDelay = 10.0;

static NSString *KeychainError(const std::string& detail)
{
    return LF("Could not use the keyring: %1", NSFromStd(detail));
}

// The login to use: the typed one, or the stored one when no password was
// typed and the user name matches. Runs on the dialing queue.
struct DialingLoginChoice
{
    std::optional<CredentialStore::Login> login;
    std::string error;
};

static DialingLoginChoice ChooseDialingLogin(const std::string& username, const std::string& password)
{
    if (!password.empty())
    {
        if (username.empty())
            return {std::nullopt, Localization::tr("Enter your FRITZ!Box username and password.")};
        return {CredentialStore::Login{username, password}, {}};
    }

    const auto stored = CredentialStore::load();
    if (stored.status == CredentialStore::Status::Failed)
        return {std::nullopt, Localization::format(Localization::tr("Could not use the keyring: %1"),
                                                   {stored.detail})};
    if (stored.status == CredentialStore::Status::Ok &&
        (username.empty() || username == stored.login.username))
        return {stored.login, {}};
    return {std::nullopt, Localization::tr("Enter your FRITZ!Box password.")};
}

@interface AppDelegate : NSObject
    <NSApplicationDelegate, UNUserNotificationCenterDelegate, NSMenuDelegate, NSTextFieldDelegate>

@property (strong) NSStatusItem *statusItem;
@property (strong) NSMenuItem *connectionItem;
@property (strong) NSMenuItem *sipItem;
@property (strong) NSMenuItem *setupItem;
@property (strong) NSMenuItem *launchAtLoginItem;
@property (strong) NSMenuItem *phoneLinksItem;
@property (strong) AppUpdater *updater;
@property (strong) NSPanel *callWindow;
@property (strong) NSTextField *callNumberField;
@property (strong) NSTextField *callQuestionLabel;
@property (strong) NSTextField *callStatusLabel;
@property (strong) NSButton *callButton;
@property (strong) NSButton *callCloseButton;
@property (strong) NSButton *callHangUpButton;
@property (strong) NSButton *callSetupButton;
@property (assign) BOOL callStarting;
@property (assign) BOOL callHangUpRequested;
@property (assign) BOOL callConnected;
@property (assign) BOOL launched;
@property (strong) NSMutableArray<NSString *> *pendingCallNumbers;
@property (strong) NSWindow *dialingWindow;
@property (strong) NSTextField *dialingUsernameField;
@property (strong) NSSecureTextField *dialingPasswordField;
@property (strong) NSPopUpButton *dialingPhonePopup;
@property (strong) NSButton *dialingLoadButton;
@property (strong) NSButton *dialingOffButton;
@property (strong) NSButton *dialingSaveButton;
@property (strong) NSTextField *dialingStatusLabel;
@property (assign) BOOL dialingBusy;
@property (assign) BOOL dialingLoginStored;
@property (strong) NSWindow *setupWindow;
@property (strong) NSTextField *usernameField;
@property (strong) NSSecureTextField *passwordField;
@property (strong) NSTextField *setupStatusLabel;
@property (strong) NSButton *configureButton;
@property (copy) NSString *detectedUsername;
@property (copy) NSString *setupHint;
@property (strong) CNContactStore *contactStore;
@property (copy) NSDictionary<NSString *, NSString *> *contactNamesByPhone;

- (void)quitApplication:(id)sender;
- (void)updateSipStatus:(NSString *)status;
- (void)showIncomingCallNotification:(const CallInfo&)call;
- (void)showSetupWindowWithUsername:(NSString *)username;
- (void)fillInUsername:(NSString *)username;
- (void)configureFritzBox:(id)sender;
- (void)requestContactsAccess;
- (void)contactsChanged:(NSNotification *)notification;
- (void)reloadContacts;
- (void)loadContacts;
- (NSString *)normalizedPhoneNumber:(NSString *)phoneNumber;
- (NSString *)getContactNameByPhoneNumber:(NSString *)phoneNumber;
- (void)startMonitor;
- (void)openSetup:(id)sender;
- (void)toggleLaunchAtLogin:(id)sender;
- (void)updateLaunchAtLoginItem;
- (void)openDialing:(id)sender;
- (void)loadDialingPhones:(id)sender;
- (void)saveDialing:(id)sender;
- (void)turnOffDialing:(id)sender;
- (void)createDialingWindow;
- (void)dialingPhoneChanged:(id)sender;
- (void)runDialingTask:(void (^)(std::stop_token))task;
- (void)setDialingBusyState:(BOOL)busy;
- (void)updateDialingButtons;
- (FritzBoxDialer::StatusCallback)dialingStatusCallback;
- (void)showDialingPhones:(const std::vector<std::string>&)phones current:(const std::string&)current;
- (void)openCall:(id)sender;
- (void)showCallWindowWithNumber:(NSString *)number;
- (void)createCallWindow;
- (void)updateCallWindow;
- (void)startCall:(id)sender;
- (void)hangUpCall:(id)sender;
- (void)closeCallWindow:(id)sender;
- (void)setUpDialingFromCall:(id)sender;
- (void)useForPhoneLinks:(id)sender;
- (void)updatePhoneLinksItem;
- (void)installEditMenu;
- (void)callStateChanged:(CallMonitor::CallState)state generation:(unsigned long)generation;

@end

@implementation AppDelegate
{
    std::thread setupThread;
    std::jthread monitorThread;
    unsigned long monitorGeneration;
    SetupPrompt setupPrompt;
    BOOL configuring;
    // The "Dialing..." window's tasks run here one at a time; dialingStop
    // is requested when quitting.
    dispatch_queue_t dialingQueue;
    std::stop_source dialingStop;
    // The call window's dial and hang-up requests run here, in order, so a
    // hang-up asked for while the box is still starting the call follows it.
    dispatch_queue_t callQueue;
    // Counts the calls shown in the call window, so a late answer from the
    // box or the closing timer of an earlier call changes nothing.
    unsigned long callGeneration;
    // Follows a started call on the FRITZ!Box call monitor (port 1012) to
    // see when it is answered and when it ends.
    std::jthread callWatch;
}

- (void)userNotificationCenter:(UNUserNotificationCenter *)center
    didReceiveNotificationResponse:(UNNotificationResponse *)response
             withCompletionHandler:(void (^)(void))completionHandler
{
    (void)center;
    [self.updater handleClickOnNotification:response.notification.request.identifier];
    completionHandler();
}

- (void)applicationDidFinishLaunching:(NSNotification *)notification
{
    (void)notification;

    // Setup Notification
    UNUserNotificationCenter *center =
        [UNUserNotificationCenter currentNotificationCenter];

    center.delegate = self;

    [center requestAuthorizationWithOptions:
        (UNAuthorizationOptionAlert | UNAuthorizationOptionSound)
        completionHandler:^(BOOL granted, NSError *error)
    {
        if (!granted)
            NSLog(@"Notification permission not granted: %@", error);
    }];

    // Contacts, read again whenever they change.
    [NSNotificationCenter.defaultCenter addObserver:self
                                           selector:@selector(contactsChanged:)
                                               name:CNContactStoreDidChangeNotification
                                             object:nil];
    [self requestContactsAccess];

    // Create the menu bar icon.
    self.statusItem = [[NSStatusBar systemStatusBar]
        statusItemWithLength:NSVariableStatusItemLength];

    self.statusItem.button.image =
        [NSImage imageWithSystemSymbolName:@"phone.connection"
                     accessibilityDescription:@"FritzMonitor"];

    self.statusItem.button.toolTip = @"FritzMonitor";

    // Build the menu.
    NSMenu *menu = [[NSMenu alloc] init];

    NSMenuItem *heading =
        [[NSMenuItem alloc] initWithTitle:@"FritzMonitor " FRITZMONITOR_VERSION
                                   action:nil
                            keyEquivalent:@""];

    heading.enabled = NO;
    [menu addItem:heading];

    [menu addItem:[NSMenuItem separatorItem]];

    // FRITZ!Box status.
    self.connectionItem =
        [[NSMenuItem alloc] initWithTitle:L("FRITZ!Box: Checking...")
                                   action:nil
                            keyEquivalent:@""];

    self.connectionItem.enabled = NO;
    [menu addItem:self.connectionItem];

    // SIP status.
    self.sipItem =
        [[NSMenuItem alloc] initWithTitle:L("SIP: Not registered")
                                   action:nil
                            keyEquivalent:@""];

    self.sipItem.enabled = NO;
    [menu addItem:self.sipItem];

    [menu addItem:[NSMenuItem separatorItem]];

    self.setupItem =
        [[NSMenuItem alloc] initWithTitle:L("Set Up FritzMonitor...")
                                   action:@selector(openSetup:)
                            keyEquivalent:@""];
    self.setupItem.target = self;
    self.setupItem.hidden = YES;
    [menu addItem:self.setupItem];

    // Launch at login (macOS 13+, via SMAppService).
    self.launchAtLoginItem =
        [[NSMenuItem alloc] initWithTitle:L("Launch at Login")
                                   action:@selector(toggleLaunchAtLogin:)
                            keyEquivalent:@""];
    self.launchAtLoginItem.target = self;
    [menu addItem:self.launchAtLoginItem];
    [self updateLaunchAtLoginItem];

    // macOS gives tel: links to FaceTime until the user picks another app.
    self.phoneLinksItem =
        [[NSMenuItem alloc] initWithTitle:L("Use FritzMonitor for Phone Links")
                                   action:@selector(useForPhoneLinks:)
                            keyEquivalent:@""];
    self.phoneLinksItem.target = self;
    [menu addItem:self.phoneLinksItem];
    [self updatePhoneLinksItem];

    [menu addItem:[NSMenuItem separatorItem]];

    NSMenuItem *dialingItem =
        [[NSMenuItem alloc] initWithTitle:L("Dialing...")
                                   action:@selector(openDialing:)
                            keyEquivalent:@""];
    dialingItem.target = self;
    [menu addItem:dialingItem];

    NSMenuItem *callItem =
        [[NSMenuItem alloc] initWithTitle:L("Call...")
                                   action:@selector(openCall:)
                            keyEquivalent:@""];
    callItem.target = self;
    [menu addItem:callItem];

    [menu addItem:[NSMenuItem separatorItem]];

    NSMenuItem *updateItem =
        [[NSMenuItem alloc] initWithTitle:@"" action:nil keyEquivalent:@""];
    [menu addItem:updateItem];
    self.updater = [[AppUpdater alloc] initWithMenuItem:updateItem];

    NSMenuItem *quitItem =
        [[NSMenuItem alloc] initWithTitle:L("Quit FritzMonitor")
                                   action:@selector(quitApplication:)
                            keyEquivalent:@"q"];

    quitItem.target = self;
    [menu addItem:quitItem];

    // Refresh the login item state each time the menu opens, since the
    // user can change it in System Settings at any time.
    menu.delegate = self;
    self.statusItem.menu = menu;

    [self installEditMenu];
    [self startMonitor];

    // tel: links that arrived while the app was starting.
    self.launched = YES;
    NSString *pending = self.pendingCallNumbers.lastObject;
    self.pendingCallNumbers = nil;
    if (pending != nil)
        [self showCallWindowWithNumber:pending];
}

// A menu bar app has no visible main menu, but text fields only get
// Cmd+C, Cmd+V, Cmd+A and Cmd+Z through one, so install a hidden Edit menu.
- (void)installEditMenu
{
    NSMenu *mainMenu = [[NSMenu alloc] init];
    NSMenuItem *editItem = [[NSMenuItem alloc] initWithTitle:@"Edit" action:nil keyEquivalent:@""];
    NSMenu *editMenu = [[NSMenu alloc] initWithTitle:@"Edit"];
    [editMenu addItemWithTitle:@"Undo" action:@selector(undo:) keyEquivalent:@"z"];
    NSMenuItem *redo = [editMenu addItemWithTitle:@"Redo" action:@selector(redo:) keyEquivalent:@"z"];
    redo.keyEquivalentModifierMask = NSEventModifierFlagCommand | NSEventModifierFlagShift;
    [editMenu addItem:[NSMenuItem separatorItem]];
    [editMenu addItemWithTitle:@"Cut" action:@selector(cut:) keyEquivalent:@"x"];
    [editMenu addItemWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"];
    [editMenu addItemWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@"v"];
    [editMenu addItemWithTitle:@"Select All" action:@selector(selectAll:) keyEquivalent:@"a"];
    editItem.submenu = editMenu;
    [mainMenu addItem:editItem];
    NSApp.mainMenu = mainMenu;
}

// tel: links from Safari, Contacts and other apps. macOS starts
// FritzMonitor if needed and always hands the link to the running copy.
- (void)application:(NSApplication *)application openURLs:(NSArray<NSURL *> *)urls
{
    (void)application;
    NSString *number = nil;
    for (NSURL *url in urls)
    {
        if ([url.scheme caseInsensitiveCompare:@"tel"] != NSOrderedSame)
            continue;
        // cleanNumber() decodes the link itself (%20, ";phone-context=...").
        const std::string cleaned = FritzBoxDialer::cleanNumber(url.absoluteString.UTF8String ?: "");
        if (!cleaned.empty())
        {
            number = NSFromStd(cleaned);
            continue;
        }
        // Not dialable: show the link's number part (without "//" and a
        // query such as "?handleType=...") so the user can correct it.
        NSString *rest = url.resourceSpecifier ?: @"";
        if ([rest hasPrefix:@"//"])
            rest = [rest substringFromIndex:2];
        const NSRange query = [rest rangeOfCharacterFromSet:
            [NSCharacterSet characterSetWithCharactersInString:@"?#"]];
        if (query.location != NSNotFound)
            rest = [rest substringToIndex:query.location];
        number = rest.stringByRemovingPercentEncoding ?: rest;
    }
    if (number == nil)
        return;

    if (!self.launched)
    {
        if (self.pendingCallNumbers == nil)
            self.pendingCallNumbers = [NSMutableArray array];
        [self.pendingCallNumbers addObject:number];
        return;
    }
    [self showCallWindowWithNumber:number];
}

// Shows a window above the other apps' windows. Since macOS 14 the system may
// refuse to activate an app the user has not just clicked, such as FritzMonitor
// opening setup by itself; its windows would then open behind the others. So
// the window floats until FritzMonitor becomes active.
- (void)bringToFront:(NSWindow *)window
{
    window.collectionBehavior |= NSWindowCollectionBehaviorMoveToActiveSpace;
    if (!NSApp.isActive)
        window.level = NSFloatingWindowLevel;
    [window makeKeyAndOrderFront:nil];
    [window orderFrontRegardless];
    [NSApp activateIgnoringOtherApps:YES];
}

- (void)applicationDidBecomeActive:(NSNotification *)notification
{
    (void)notification;
    // Active now, so these behave like normal windows again.
    self.setupWindow.level = NSNormalWindowLevel;
    self.dialingWindow.level = NSNormalWindowLevel;
}

- (void)openSetup:(id)sender
{
    (void)sender;
    if (self.setupWindow != nil)
    {
        [self bringToFront:self.setupWindow];
    }
    else
    {
        [self showSetupWindowWithUsername:self.detectedUsername];
        self.setupStatusLabel.stringValue = self.setupHint ?: @"";
    }
}

- (void)startMonitor
{
    const unsigned long generation = ++monitorGeneration;
    AppDelegate *app = self;
    monitorThread = std::jthread([app, generation](std::stop_token stop)
    {
        ConnectionMonitor monitor(
            [app, generation](MonitorStatus status)
            {
                dispatch_async(dispatch_get_main_queue(), ^{
                    if (generation != app->monitorGeneration || app->configuring)
                        return;
                    if (status.state == MonitorState::Checking)
                        return;
                    const bool showSetup = app->setupPrompt.update(status.state);
                    if (status.state == MonitorState::NotDetected)
                        app.connectionItem.title = L("FRITZ!Box: Not detected");
                    else if (!status.ip.empty())
                        app.connectionItem.title = LF("FRITZ!Box: Detected (%1)",
                            [NSString stringWithUTF8String:status.ip.c_str()]);
                    switch (status.state)
                    {
                        case MonitorState::NotDetected:
                            [app updateSipStatus:L("SIP: Not registered")];
                            // Setup may stay open; it reports a missing box itself.
                            app.setupItem.hidden = YES;
                            break;
                        case MonitorState::PasswordMissing:
                            [app updateSipStatus:L("SIP: Not set up on this computer")];
                            if (!app.setupWindow.isVisible)
                                app.detectedUsername = [NSString stringWithUTF8String:status.username.c_str()];
                            else
                                [app fillInUsername:[NSString stringWithUTF8String:status.username.c_str()]];
                            app.setupHint = L("Log in to the FRITZ!Box once to set up FritzMonitor on this computer.");
                            app.setupItem.hidden = NO;
                            if (showSetup)
                            {
                                [app openSetup:nil];
                                app.setupStatusLabel.stringValue = app.setupHint;
                            }
                            break;
                        case MonitorState::KeyringFailed:
                            [app updateSipStatus:L("SIP: Keyring locked or not available")];
                            app.setupItem.hidden = NO;
                            break;
                        case MonitorState::Registering:
                            [app updateSipStatus:L("SIP: Registering...")];
                            break;
                        case MonitorState::Registered:
                            [app updateSipStatus:L("SIP: Registered")];
                            app.setupItem.hidden = YES;
                            [app.setupWindow close];
                            app.setupWindow = nil;
                            break;
                        case MonitorState::ChallengeTimeoutRetry:
                            [app updateSipStatus:L("SIP: No response; retrying...")];
                            break;
                        case MonitorState::RegistrationRejected:
                        case MonitorState::ChallengeTimeoutSetup:
                            [app updateSipStatus:status.state == MonitorState::RegistrationRejected
                                ? L("SIP: Registration rejected") : L("SIP: No response; setup may be needed")];
                            if (!app.setupWindow.isVisible)
                                app.detectedUsername = [NSString stringWithUTF8String:status.username.c_str()];
                            app.setupHint = status.state == MonitorState::RegistrationRejected
                                ? L("SIP registration was rejected. Check or configure the IP phone.")
                                : L("The FRITZ!Box did not answer SIP. The IP phone may need setup.");
                            app.setupItem.hidden = NO;
                            if (showSetup)
                            {
                                [app openSetup:nil];
                                app.setupStatusLabel.stringValue = app.setupHint;
                            }
                            break;
                        case MonitorState::NetworkError:
                        case MonitorState::ProtocolError:
                            [app updateSipStatus:status.state == MonitorState::NetworkError
                                ? L("SIP: Network error; retrying...") : L("SIP: Protocol error; retrying...")];
                            break;
                        case MonitorState::Checking:
                            break;
                    }
                });
            },
            [app, generation](const CallInfo& call)
            {
                const CallInfo callCopy = call;
                dispatch_async(dispatch_get_main_queue(), ^{
                    if (generation == app->monitorGeneration)
                        [app showIncomingCallNotification:callCopy];
                });
            },
            CredentialStore::loadPhonePassword);
        monitor.run(stop);
    });
}

// The setup window can open before the box has told us its user.
- (void)fillInUsername:(NSString *)username
{
    if (self.usernameField == nil || self.usernameField.stringValue.length > 0 || username.length == 0)
        return;
    const BOOL editing = self.usernameField.currentEditor != nil;
    self.usernameField.stringValue = username;
    if (editing)
        [self.setupWindow makeFirstResponder:self.passwordField];
}

- (void)updateSipStatus:(NSString *)status
{
    self.sipItem.title = status;
}

- (void)showSetupWindowWithUsername:(NSString *)username
{
    self.detectedUsername = username;

    const CGFloat height = 270.0;

    self.setupWindow = [[NSWindow alloc]
        initWithContentRect:NSMakeRect(0, 0, 440, height)
                  styleMask:(NSWindowStyleMaskTitled |
                             NSWindowStyleMaskClosable)
                    backing:NSBackingStoreBuffered
                      defer:NO];

    self.setupWindow.title = L("Set Up FritzMonitor");
    self.setupWindow.releasedWhenClosed = NO;

    NSView *content = self.setupWindow.contentView;

    NSTextField *description =
        [NSTextField wrappingLabelWithString:
            L("Enter your FRITZ!Box username and password to configure FritzMonitor.")];

    // Two lines leave room for longer translations.
    description.frame = NSMakeRect(20, height - 54, 400, 38);
    [content addSubview:description];

    // Always shown: the box's last user may not have the right for phone
    // settings, so another name must be possible.
    NSTextField *usernameLabel =
        [NSTextField labelWithString:L("FRITZ!Box username")];

    usernameLabel.frame = NSMakeRect(20, height - 80, 400, 18);
    [content addSubview:usernameLabel];

    self.usernameField = [[NSTextField alloc]
        initWithFrame:NSMakeRect(20, height - 112, 400, 24)];

    self.usernameField.placeholderString = L("Username");
    self.usernameField.stringValue = username ?: @"";
    [content addSubview:self.usernameField];

    const CGFloat passwordLabelY = 132;

    NSTextField *passwordLabel =
        [NSTextField labelWithString:L("FRITZ!Box password")];

    passwordLabel.frame = NSMakeRect(20, passwordLabelY, 400, 18);
    [content addSubview:passwordLabel];

    self.passwordField = [[NSSecureTextField alloc]
        initWithFrame:NSMakeRect(20, passwordLabelY - 32, 400, 24)];

    self.passwordField.placeholderString = L("Password");
    [content addSubview:self.passwordField];

    self.setupStatusLabel =
        [NSTextField wrappingLabelWithString:@""];

    self.setupStatusLabel.frame = NSMakeRect(20, 44, 400, 34);
    self.setupStatusLabel.textColor = NSColor.secondaryLabelColor;
    [content addSubview:self.setupStatusLabel];

    self.configureButton = [NSButton
        buttonWithTitle:L("Configure")
                 target:self
                 action:@selector(configureFritzBox:)];

    self.configureButton.frame = NSMakeRect(320, 12, 100, 30);
    self.configureButton.bezelStyle = NSBezelStyleRounded;
    self.configureButton.keyEquivalent = @"\r";
    [content addSubview:self.configureButton];

    [self.setupWindow center];
    [self bringToFront:self.setupWindow];

    [self.setupWindow makeFirstResponder:username.length > 0 ? self.passwordField : self.usernameField];
}


- (void)configureFritzBox:(id)sender
{
    (void)sender;

    // If setup already succeeded, the button now closes the window.
    if ([self.configureButton.title isEqualToString:L("Close")])
    {
        [self.setupWindow close];
        return;
    }

    // Collect the credentials before starting the worker.
    NSString *usernameText = [self.usernameField.stringValue
        stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceAndNewlineCharacterSet];

    NSString *passwordText = self.passwordField.stringValue;

    if (usernameText.length == 0 || passwordText.length == 0)
    {
        self.setupStatusLabel.stringValue =
            L("Please enter your username and password.");
        return;
    }

    // Do not allow concurrent setup operations.
    self.configureButton.enabled = NO;
    self.setupStatusLabel.stringValue = L("Starting setup...");
    configuring = YES;
    ++monitorGeneration;
    monitorThread.request_stop();

    // A completed std::thread remains joinable until joined.
    if (setupThread.joinable())
        setupThread.join();

    const std::string username = usernameText.UTF8String;
    const std::string password = passwordText.UTF8String;

    // Keep the delegate alive while the worker is running.
    AppDelegate *app = self;

    setupThread = std::thread(
        [app, username, password]()
        {
            bool success = false;

            {
                if (app->monitorThread.joinable())
                    app->monitorThread.join();
                FritzBox box;
                FritzBoxSetup setup(box);

                setup.setStatusCallback(
                    [app](const std::string& message)
                    {
                        NSString *status =
                            [NSString stringWithUTF8String:
                                message.c_str()];

                        dispatch_async(
                            dispatch_get_main_queue(),
                            ^{
                                if (app.setupWindow == nil ||
                                    !app.setupWindow.isVisible)
                                    return;

                                app.setupStatusLabel.stringValue =
                                    status;
                            });
                    });

                setup.setPhonePasswordSaver([](const std::string& phonePassword) {
                    std::string detail;
                    if (CredentialStore::savePhonePassword(phonePassword, &detail) ==
                        CredentialStore::Status::Ok)
                        return true;
                    std::cerr << "Keychain: " << detail << '\n';
                    return false;
                });

                success = setup.initialize(username, password);
            }

            // Clear the password copy as soon as practical.
            // std::string does not guarantee secure memory erasure.
            dispatch_async(
                dispatch_get_main_queue(),
                ^{
                    app->configuring = NO;

                    if (success)
                    {
                        [app.setupWindow close];
                        app.setupWindow = nil;
                    }
                    else if (app.setupWindow != nil)
                    {
                        app.configureButton.enabled = YES;
                        if (app.setupStatusLabel.stringValue.length == 0)
                            app.setupStatusLabel.stringValue =
                                L("Setup failed. Please try again.");
                    }
                    [app startMonitor];
                });
        });
}



- (void)requestContactsAccess
{
    self.contactStore = [[CNContactStore alloc] init];

    CNAuthorizationStatus status =
        [CNContactStore authorizationStatusForEntityType:
            CNEntityTypeContacts];

    if (status == CNAuthorizationStatusAuthorized)
    {
        dispatch_async(dispatch_get_global_queue(
            QOS_CLASS_USER_INITIATED, 0), ^{
                [self loadContacts];
            });
        return;
    }

    if (status != CNAuthorizationStatusNotDetermined)
    {
        NSLog(@"FritzMonitor has no Contacts access.");
        return;
    }

    [self.contactStore requestAccessForEntityType:
        CNEntityTypeContacts
        completionHandler:^(BOOL granted, NSError *error)
    {
        if (granted)
        {
            dispatch_async(dispatch_get_global_queue(
                QOS_CLASS_USER_INITIATED, 0), ^{
                    [self loadContacts];
                });
        }
        else if (error)
        {
            NSLog(@"Contacts access error: %@", error);
        }
    }];
}

// One edit or an iCloud sync sends several of these; wait for the last one.
- (void)contactsChanged:(NSNotification *)notification
{
    (void)notification;
    dispatch_async(dispatch_get_main_queue(), ^{
        [NSObject cancelPreviousPerformRequestsWithTarget:self
                                                 selector:@selector(reloadContacts)
                                                   object:nil];
        [self performSelector:@selector(reloadContacts) withObject:nil afterDelay:1.0];
    });
}

- (void)reloadContacts
{
    if ([CNContactStore authorizationStatusForEntityType:CNEntityTypeContacts] !=
        CNAuthorizationStatusAuthorized)
        return;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        [self loadContacts];
    });
}

- (NSString *)normalizedPhoneNumber:(NSString *)phoneNumber
{
    const char *utf8 = phoneNumber.UTF8String;
    if (utf8 == nullptr)
        return nil;

    const std::string key = PhoneNumber::germanMatchKey(utf8);
    return key.empty() ? nil : [NSString stringWithUTF8String:key.c_str()];
}

- (void)loadContacts
{
    NSArray *keysToFetch = @[
        CNContactGivenNameKey,
        CNContactFamilyNameKey,
        CNContactPhoneNumbersKey
    ];

    CNContactFetchRequest *request =
        [[CNContactFetchRequest alloc] initWithKeysToFetch:keysToFetch];

    // Every contact name for a number, in Contacts order: a shared number
    // (e.g. a family landline) shows all of them, like the Linux vCard import.
    NSMutableDictionary<NSString *, NSMutableArray<NSString *> *> *namesByPhone =
        [NSMutableDictionary dictionary];

    NSError *error = nil;

    BOOL success = [self.contactStore enumerateContactsWithFetchRequest:
        request
        error:&error
        usingBlock:^(CNContact *contact, BOOL *stop)
    {
        NSMutableArray<NSString *> *nameParts =
            [NSMutableArray array];

        if (contact.givenName.length > 0)
            [nameParts addObject:contact.givenName];

        if (contact.familyName.length > 0)
            [nameParts addObject:contact.familyName];

        NSString *name = [nameParts componentsJoinedByString:@" "];

        if (name.length == 0)
            return;

        for (CNLabeledValue<CNPhoneNumber *> *entry
             in contact.phoneNumbers)
        {
            NSString *number =
                [self normalizedPhoneNumber:entry.value.stringValue];

            if (number.length == 0)
                continue;

            NSMutableArray<NSString *> *names = namesByPhone[number];
            if (names == nil)
                namesByPhone[number] = [NSMutableArray arrayWithObject:name];
            else if (![names containsObject:name])
                [names addObject:name];
        }
    }];

    if (!success)
    {
        NSLog(@"Could not load contacts: %@", error);
        return;
    }

    NSMutableDictionary<NSString *, NSString *> *contacts =
        [NSMutableDictionary dictionaryWithCapacity:namesByPhone.count];
    [namesByPhone enumerateKeysAndObjectsUsingBlock:
        ^(NSString *number, NSMutableArray<NSString *> *names, BOOL *stop)
    {
        std::vector<std::string> utf8Names;
        for (NSString *name in names)
            if (const char *utf8 = name.UTF8String)
                utf8Names.emplace_back(utf8);
        const std::string joined = CallPresentation::joinContactNames(utf8Names);
        contacts[number] = [NSString stringWithUTF8String:joined.c_str()];
    }];

    // Publish the completed cache on the main thread.
    dispatch_async(dispatch_get_main_queue(), ^{
        self.contactNamesByPhone = [contacts copy];
        // A call window opened by a tel: link at launch can now show the name.
        if (self.callWindow.isVisible)
            [self updateCallWindow];
    });
}

- (NSString *)getContactNameByPhoneNumber:(NSString *)phoneNumber
{
    if (phoneNumber.length == 0)
        return nil;

    NSString *normalized =
        [self normalizedPhoneNumber:phoneNumber];

    if (normalized.length == 0)
        return nil;

    return self.contactNamesByPhone[normalized];
}

- (void)showIncomingCallNotification:(const CallInfo&)call
{
    NSString *callerNumber =
        [NSString stringWithUTF8String:call.caller.c_str()] ?: @"";

    NSString *contactName =
        [self getContactNameByPhoneNumber:callerNumber];
    const std::string message = CallPresentation::message(
        call, contactName.UTF8String ?: "");

    UNMutableNotificationContent *content =
        [[UNMutableNotificationContent alloc] init];

    content.title = L("Incoming call");
    content.body = [NSString stringWithUTF8String:message.c_str()] ?: @"";
    content.sound = [UNNotificationSound defaultSound];

    UNNotificationRequest *request =
        [UNNotificationRequest requestWithIdentifier:
            [[NSUUID UUID] UUIDString]
        content:content
        trigger:nil];

    [[UNUserNotificationCenter currentNotificationCenter]
        addNotificationRequest:request
        withCompletionHandler:^(NSError *error)
    {
        if (error)
            NSLog(@"Could not schedule notification: %@", error);
    }];
}

- (void)menuNeedsUpdate:(NSMenu *)menu
{
    (void)menu;
    [self updateLaunchAtLoginItem];
    [self updatePhoneLinksItem];
}

- (void)updateLaunchAtLoginItem
{
    if (@available(macOS 13.0, *))
    {
        switch (SMAppService.mainAppService.status)
        {
            case SMAppServiceStatusEnabled:
                self.launchAtLoginItem.title = L("Launch at Login");
                self.launchAtLoginItem.state = NSControlStateValueOn;
                break;

            case SMAppServiceStatusRequiresApproval:
                // Registered, but the user switched it off (or has not yet
                // allowed it) in System Settings > Login Items.
                self.launchAtLoginItem.title =
                    L("Launch at Login (Needs Approval in Settings...)");
                self.launchAtLoginItem.state = NSControlStateValueMixed;
                break;

            case SMAppServiceStatusNotRegistered:
            case SMAppServiceStatusNotFound:
            default:
                self.launchAtLoginItem.title = L("Launch at Login");
                self.launchAtLoginItem.state = NSControlStateValueOff;
                break;
        }
        self.launchAtLoginItem.hidden = NO;
    }
    else
    {
        self.launchAtLoginItem.hidden = YES;
    }
}

- (void)toggleLaunchAtLogin:(id)sender
{
    (void)sender;

    if (@available(macOS 13.0, *))
    {
        SMAppService *service = SMAppService.mainAppService;
        NSError *error = nil;

        switch (service.status)
        {
            case SMAppServiceStatusEnabled:
                if (![service unregisterAndReturnError:&error])
                    NSLog(@"Could not remove login item: %@", error);
                break;

            case SMAppServiceStatusRequiresApproval:
                // Only the user can approve it; take them there.
                [SMAppService openSystemSettingsLoginItems];
                break;

            case SMAppServiceStatusNotRegistered:
            case SMAppServiceStatusNotFound:
            default:
                if (![service registerAndReturnError:&error])
                    NSLog(@"Could not add login item: %@", error);
                else if (service.status == SMAppServiceStatusRequiresApproval)
                    [SMAppService openSystemSettingsLoginItems];
                break;
        }

        if (error)
        {
            NSAlert *alert = [[NSAlert alloc] init];
            alert.messageText = L("Could not change Launch at Login");
            alert.informativeText = LF(
                "%1\n\nYou can add FritzMonitor manually in System "
                "Settings > General > Login Items.",
                error.localizedDescription);
            [alert addButtonWithTitle:L("Open Login Items")];
            [alert addButtonWithTitle:L("OK")];
            [NSApp activateIgnoringOtherApps:YES];
            if ([alert runModal] == NSAlertFirstButtonReturn)
                [SMAppService openSystemSettingsLoginItems];
        }
    }

    [self updateLaunchAtLoginItem];
}

// ============================================================
// Dialing through the FRITZ!Box dial helper
// ============================================================

- (void)openDialing:(id)sender
{
    (void)sender;
    if (dialingQueue == nil)
        dialingQueue = dispatch_queue_create("FritzMonitor.dialing", DISPATCH_QUEUE_SERIAL);

    if (self.dialingWindow != nil && self.dialingWindow.isVisible)
    {
        [self bringToFront:self.dialingWindow];
        return;
    }
    if (self.dialingWindow == nil)
        [self createDialingWindow];

    [self.dialingWindow center];
    [self bringToFront:self.dialingWindow];
    if (self.dialingBusy)
        return;

    // Fresh start each time: what is stored, then the box's phones.
    [self.dialingPhonePopup removeAllItems];
    self.dialingPasswordField.stringValue = @"";
    self.dialingPasswordField.placeholderString = L("Password");
    self.dialingLoginStored = NO;
    self.dialingStatusLabel.stringValue = L("Loading...");
    [self runDialingTask:^(std::stop_token stop) {
        const auto stored = CredentialStore::load();
        std::string username = stored.login.username;
        if (stored.status != CredentialStore::Status::Ok)
        {
            FritzBox box;
            if (box.isDetected())
                username = FritzBoxSetup::getDefaultUsername(box.getIp(), 80, stop, std::chrono::seconds(2))
                               .value_or("");
        }
        const auto status = stored.status;
        const std::string detail = stored.detail;
        dispatch_async(dispatch_get_main_queue(), ^{
            [self setDialingBusyState:NO];
            self.dialingLoginStored = status == CredentialStore::Status::Ok;
            self.dialingUsernameField.stringValue = NSFromStd(username);
            if (self.dialingLoginStored)
                self.dialingPasswordField.placeholderString = L("Stored in the keyring");
            if (status == CredentialStore::Status::Failed)
                self.dialingStatusLabel.stringValue = KeychainError(detail);
            else if (self.dialingLoginStored)
                [self loadDialingPhones:nil];
            else
                self.dialingStatusLabel.stringValue = L("Enter your FRITZ!Box login and load the phones.");
            [self updateDialingButtons];
        });
    }];
}

- (void)createDialingWindow
{
    const CGFloat width = 480.0;
    const CGFloat height = 370.0;
    self.dialingWindow = [[NSWindow alloc]
        initWithContentRect:NSMakeRect(0, 0, width, height)
                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    self.dialingWindow.title = L("Dialing");
    self.dialingWindow.releasedWhenClosed = NO;
    NSView *content = self.dialingWindow.contentView;

    NSTextField *description = [NSTextField wrappingLabelWithString:L(
        "FritzMonitor can start calls through the FRITZ!Box dial helper: pick up the phone "
        "chosen here and the FRITZ!Box dials the number. Your FRITZ!Box login is kept in the "
        "system keyring.")];
    // Room for four lines: the German text is longer.
    description.frame = NSMakeRect(20, height - 100, width - 40, 84);
    [content addSubview:description];

    NSTextField *usernameLabel = [NSTextField labelWithString:L("FRITZ!Box username")];
    usernameLabel.frame = NSMakeRect(20, height - 132, 170, 18);
    [content addSubview:usernameLabel];
    self.dialingUsernameField = [[NSTextField alloc] initWithFrame:NSMakeRect(190, height - 136, width - 210, 24)];
    self.dialingUsernameField.placeholderString = L("Username");
    [content addSubview:self.dialingUsernameField];

    NSTextField *passwordLabel = [NSTextField labelWithString:L("FRITZ!Box password")];
    passwordLabel.frame = NSMakeRect(20, height - 166, 170, 18);
    [content addSubview:passwordLabel];
    self.dialingPasswordField = [[NSSecureTextField alloc] initWithFrame:NSMakeRect(190, height - 170, width - 210, 24)];
    self.dialingPasswordField.placeholderString = L("Password");
    [content addSubview:self.dialingPasswordField];

    NSTextField *phoneLabel = [NSTextField labelWithString:L("Phone for dialing")];
    phoneLabel.frame = NSMakeRect(20, height - 200, 170, 18);
    [content addSubview:phoneLabel];
    self.dialingPhonePopup = [[NSPopUpButton alloc] initWithFrame:NSMakeRect(188, height - 205, 162, 26)
                                                        pullsDown:NO];
    self.dialingPhonePopup.target = self;
    self.dialingPhonePopup.action = @selector(dialingPhoneChanged:);
    [content addSubview:self.dialingPhonePopup];
    self.dialingLoadButton = [NSButton buttonWithTitle:L("Load Phones")
                                                target:self
                                                action:@selector(loadDialingPhones:)];
    self.dialingLoadButton.frame = NSMakeRect(354, height - 206, width - 370, 30);
    [content addSubview:self.dialingLoadButton];

    self.dialingStatusLabel = [NSTextField wrappingLabelWithString:@""];
    self.dialingStatusLabel.frame = NSMakeRect(20, 52, width - 40, 100);
    self.dialingStatusLabel.textColor = NSColor.secondaryLabelColor;
    [content addSubview:self.dialingStatusLabel];

    self.dialingOffButton = [NSButton buttonWithTitle:L("Turn Off Dialing")
                                               target:self
                                               action:@selector(turnOffDialing:)];
    self.dialingOffButton.frame = NSMakeRect(14, 12, 170, 30);
    [content addSubview:self.dialingOffButton];


    self.dialingSaveButton = [NSButton buttonWithTitle:L("Save")
                                                target:self
                                                action:@selector(saveDialing:)];
    self.dialingSaveButton.frame = NSMakeRect(width - 120, 12, 106, 30);
    self.dialingSaveButton.keyEquivalent = @"\r";
    [content addSubview:self.dialingSaveButton];

    [self updateDialingButtons];
}

- (void)dialingPhoneChanged:(id)sender
{
    (void)sender;
    [self updateDialingButtons];
}

// Runs one task on the dialing queue; the task ends by dispatching its
// result to the main queue and calling setDialingBusyState:NO there.
- (void)runDialingTask:(void (^)(std::stop_token))task
{
    [self setDialingBusyState:YES];
    dialingStop = std::stop_source();
    const std::stop_token stop = dialingStop.get_token();
    dispatch_async(dialingQueue, ^{
        task(stop);
    });
}

- (void)setDialingBusyState:(BOOL)busy
{
    self.dialingBusy = busy;
    self.dialingUsernameField.enabled = !busy;
    self.dialingPasswordField.enabled = !busy;
    self.dialingPhonePopup.enabled = !busy;
    [self updateDialingButtons];
}

- (void)updateDialingButtons
{
    const BOOL phoneChosen = self.dialingPhonePopup.indexOfSelectedItem >= 0;
    NSString *saved = [NSUserDefaults.standardUserDefaults stringForKey:DialingPhoneKey];
    const BOOL on = saved.length > 0 || self.dialingLoginStored;
    self.dialingLoadButton.enabled = !self.dialingBusy;
    self.dialingSaveButton.enabled = !self.dialingBusy && phoneChosen;
    self.dialingOffButton.enabled = !self.dialingBusy && on;
    self.dialingOffButton.hidden = !on;
}

// Status texts from the dialer (such as the confirmation on the box).
- (FritzBoxDialer::StatusCallback)dialingStatusCallback
{
    AppDelegate *app = self;
    return [app](const std::string& message) {
        NSString *text = NSFromStd(message);
        dispatch_async(dispatch_get_main_queue(), ^{
            app.dialingStatusLabel.stringValue = text;
        });
    };
}

- (void)showDialingPhones:(const std::vector<std::string>&)phones current:(const std::string&)current
{
    NSString *saved = [NSUserDefaults.standardUserDefaults stringForKey:DialingPhoneKey] ?: @"";
    [self.dialingPhonePopup removeAllItems];
    for (const auto& phone : phones)
        [self.dialingPhonePopup addItemWithTitle:NSFromStd(phone)];

    NSInteger index = [self.dialingPhonePopup indexOfItemWithTitle:saved];
    if (index < 0)
        index = [self.dialingPhonePopup indexOfItemWithTitle:NSFromStd(current)];
    if (index < 0 && self.dialingPhonePopup.numberOfItems > 0)
        index = 0;
    if (index >= 0)
        [self.dialingPhonePopup selectItemAtIndex:index];

    if (phones.empty())
        self.dialingStatusLabel.stringValue = L("The FRITZ!Box lists no phone that the dial helper can ring.");
    else if (saved.length > 0 && [self.dialingPhonePopup indexOfItemWithTitle:saved] < 0)
        self.dialingStatusLabel.stringValue =
            LF("The saved phone \"%1\" is no longer on the FRITZ!Box. Pick another one.", saved);
    else if (saved.length > 0)
        self.dialingStatusLabel.stringValue = L("Dialing is on.");
    else
        self.dialingStatusLabel.stringValue = L("Pick the phone for dialing, then save.");
    [self updateDialingButtons];
}

- (void)loadDialingPhones:(id)sender
{
    (void)sender;
    if (self.dialingBusy)
        return;
    const std::string username =
        [self.dialingUsernameField.stringValue stringByTrimmingCharactersInSet:
            NSCharacterSet.whitespaceAndNewlineCharacterSet].UTF8String ?: "";
    const std::string password = self.dialingPasswordField.stringValue.UTF8String ?: "";
    const FritzBoxDialer::StatusCallback statusCallback = [self dialingStatusCallback];
    self.dialingStatusLabel.stringValue = L("Loading the phones from the FRITZ!Box...");
    [self runDialingTask:^(std::stop_token stop) {
        (void)stop;
        const auto choice = ChooseDialingLogin(username, password);
        if (!choice.login)
        {
            NSString *error = NSFromStd(choice.error);
            dispatch_async(dispatch_get_main_queue(), ^{
                [self setDialingBusyState:NO];
                self.dialingStatusLabel.stringValue = error;
            });
            return;
        }

        FritzBox box;
        FritzBoxDialer dialer(box);
        dialer.setCredentials(choice.login->username, choice.login->password);
        dialer.setStatusCallback(statusCallback);
        const auto list = dialer.listPhones();
        // The phone the box's dial helper rings now, as a sensible default.
        const std::string current = list.result.ok() ? dialer.currentPhone() : std::string{};
        dispatch_async(dispatch_get_main_queue(), ^{
            [self setDialingBusyState:NO];
            if (!list.result.ok())
            {
                [self.dialingPhonePopup removeAllItems];
                self.dialingStatusLabel.stringValue = NSFromStd(FritzBoxDialer::describe(list.result.error));
                [self updateDialingButtons];
                return;
            }
            [self showDialingPhones:list.phones current:current];
        });
    }];
}

- (void)saveDialing:(id)sender
{
    (void)sender;
    if (self.dialingBusy || self.dialingPhonePopup.indexOfSelectedItem < 0)
        return;
    const std::string phone = self.dialingPhonePopup.titleOfSelectedItem.UTF8String ?: "";
    const std::string username =
        [self.dialingUsernameField.stringValue stringByTrimmingCharactersInSet:
            NSCharacterSet.whitespaceAndNewlineCharacterSet].UTF8String ?: "";
    const std::string password = self.dialingPasswordField.stringValue.UTF8String ?: "";
    const FritzBoxDialer::StatusCallback statusCallback = [self dialingStatusCallback];
    self.dialingStatusLabel.stringValue = L("Setting the phone on the FRITZ!Box...");
    [self runDialingTask:^(std::stop_token stop) {
        (void)stop;
        const auto choice = ChooseDialingLogin(username, password);
        NSString *message = nil;
        BOOL saved = NO;
        if (!choice.login)
        {
            message = NSFromStd(choice.error);
        }
        else
        {
            // Setting the phone checks the login, and the box may ask for
            // its confirmation now instead of on the first call.
            FritzBox box;
            FritzBoxDialer dialer(box);
            dialer.setCredentials(choice.login->username, choice.login->password);
            dialer.setStatusCallback(statusCallback);
            const auto result = dialer.usePhone(phone);
            std::string detail;
            if (!result.ok())
                message = NSFromStd(FritzBoxDialer::describe(result.error));
            else if (CredentialStore::save(*choice.login, &detail) != CredentialStore::Status::Ok)
                message = KeychainError(detail);
            else
            {
                saved = YES;
                message = LF("Dialing is on. Calls go through \"%1\".", NSFromStd(phone));
            }
        }
        NSString *storedUsername = choice.login ? NSFromStd(choice.login->username) : nil;
        NSString *phoneName = NSFromStd(phone);
        dispatch_async(dispatch_get_main_queue(), ^{
            [self setDialingBusyState:NO];
            if (saved)
            {
                [NSUserDefaults.standardUserDefaults setObject:phoneName forKey:DialingPhoneKey];
                self.dialingLoginStored = YES;
                self.dialingUsernameField.stringValue = storedUsername;
                self.dialingPasswordField.stringValue = @"";
                self.dialingPasswordField.placeholderString = L("Stored in the keyring");
            }
            self.dialingStatusLabel.stringValue = message;
            [self updateDialingButtons];
            if (self.callWindow.isVisible)
                [self updateCallWindow];
        });
    }];
}

- (void)turnOffDialing:(id)sender
{
    (void)sender;
    if (self.dialingBusy)
        return;

    NSAlert *alert = [[NSAlert alloc] init];
    alert.messageText = L("Turn Off Dialing");
    alert.informativeText = L("Turn off dialing and remove the FRITZ!Box login from the keyring?");
    [alert addButtonWithTitle:L("Turn Off Dialing")];
    [alert addButtonWithTitle:L("Cancel")];
    [NSApp activateIgnoringOtherApps:YES];
    if ([alert runModal] != NSAlertFirstButtonReturn)
        return;

    self.dialingStatusLabel.stringValue = L("Removing the login from the keyring...");
    [self runDialingTask:^(std::stop_token stop) {
        (void)stop;
        std::string detail;
        const bool removed = CredentialStore::remove(&detail) == CredentialStore::Status::Ok;
        NSString *error = removed ? nil : KeychainError(detail);
        dispatch_async(dispatch_get_main_queue(), ^{
            [self setDialingBusyState:NO];
            if (!removed)
            {
                self.dialingStatusLabel.stringValue = error;
                return;
            }
            [NSUserDefaults.standardUserDefaults removeObjectForKey:DialingPhoneKey];
            self.dialingLoginStored = NO;
            self.dialingPasswordField.stringValue = @"";
            self.dialingPasswordField.placeholderString = L("Password");
            self.dialingStatusLabel.stringValue =
                L("Dialing is off. The FRITZ!Box login was removed from the keyring.");
            [self updateDialingButtons];
            if (self.callWindow.isVisible)
                [self updateCallWindow];
        });
    }];
}

// ============================================================
// Calling: tel: links and "Call..."
// ============================================================

- (void)openCall:(id)sender
{
    (void)sender;
    [self showCallWindowWithNumber:nil];
}

// Shows the call window with number filled in (nil keeps what is there,
// for "Call..."). While the box is still starting a call, the window is
// only brought to the front, so a second link cannot replace that call.
- (void)showCallWindowWithNumber:(NSString *)number
{
    if (callQueue == nil)
        callQueue = dispatch_queue_create("FritzMonitor.call", DISPATCH_QUEUE_SERIAL);
    if (self.callWindow == nil)
        [self createCallWindow];

    if (!self.callStarting)
    {
        ++callGeneration;
        callWatch.request_stop();
        self.callHangUpRequested = NO;
        self.callConnected = NO;
        if (number != nil)
            self.callNumberField.stringValue = number;
        self.callNumberField.editable = YES;
        self.callNumberField.enabled = YES;
        self.callStatusLabel.stringValue = @"";
        self.callHangUpButton.hidden = YES;
        self.callCloseButton.title = L("Cancel");
        [self updateCallWindow];
    }

    self.callWindow.level = NSFloatingWindowLevel;
    [self.callWindow center];
    [self.callWindow makeKeyAndOrderFront:nil];
    [NSApp activateIgnoringOtherApps:YES];
    if (!self.callStarting)
        [self.callWindow makeFirstResponder:self.callNumberField];
}

- (void)createCallWindow
{
    const CGFloat width = 440.0;
    const CGFloat height = 200.0;
    self.callWindow = [[NSPanel alloc]
        initWithContentRect:NSMakeRect(0, 0, width, height)
                  styleMask:(NSWindowStyleMaskTitled | NSWindowStyleMaskClosable)
                    backing:NSBackingStoreBuffered
                      defer:NO];
    self.callWindow.title = L("Call");
    self.callWindow.releasedWhenClosed = NO;
    self.callWindow.hidesOnDeactivate = NO;
    // Stay above the browser or Contacts window the link came from.
    self.callWindow.level = NSFloatingWindowLevel;
    NSView *content = self.callWindow.contentView;

    NSTextField *numberLabel = [NSTextField labelWithString:L("Phone number")];
    numberLabel.frame = NSMakeRect(20, height - 38, 130, 18);
    [content addSubview:numberLabel];
    self.callNumberField = [[NSTextField alloc] initWithFrame:NSMakeRect(150, height - 42, width - 170, 24)];
    self.callNumberField.delegate = self;
    [content addSubview:self.callNumberField];

    self.callQuestionLabel = [NSTextField wrappingLabelWithString:@""];
    self.callQuestionLabel.frame = NSMakeRect(20, height - 92, width - 40, 40);
    self.callQuestionLabel.font = [NSFont boldSystemFontOfSize:NSFont.systemFontSize];
    [content addSubview:self.callQuestionLabel];

    self.callStatusLabel = [NSTextField wrappingLabelWithString:@""];
    self.callStatusLabel.frame = NSMakeRect(20, 48, width - 40, 54);
    self.callStatusLabel.textColor = NSColor.secondaryLabelColor;
    [content addSubview:self.callStatusLabel];

    self.callHangUpButton = [NSButton buttonWithTitle:L("Hang Up")
                                               target:self
                                               action:@selector(hangUpCall:)];
    self.callHangUpButton.frame = NSMakeRect(14, 12, 130, 30);
    self.callHangUpButton.hidden = YES;
    [content addSubview:self.callHangUpButton];

    self.callCloseButton = [NSButton buttonWithTitle:L("Cancel")
                                              target:self
                                              action:@selector(closeCallWindow:)];
    self.callCloseButton.frame = NSMakeRect(width - 246, 12, 120, 30);
    self.callCloseButton.keyEquivalent = @"\033";
    [content addSubview:self.callCloseButton];

    // Call and "Set Up Dialing..." share the default button's place.
    self.callButton = [NSButton buttonWithTitle:L("Call")
                                         target:self
                                         action:@selector(startCall:)];
    self.callButton.frame = NSMakeRect(width - 120, 12, 106, 30);
    self.callButton.keyEquivalent = @"\r";
    [content addSubview:self.callButton];

    self.callSetupButton = [NSButton buttonWithTitle:L("Set Up Dialing...")
                                              target:self
                                              action:@selector(setUpDialingFromCall:)];
    self.callSetupButton.frame = NSMakeRect(width - 246, 12, 232, 30);
    self.callSetupButton.hidden = YES;
    [content addSubview:self.callSetupButton];
}

- (void)controlTextDidChange:(NSNotification *)notification
{
    if (notification.object == self.callNumberField)
        [self updateCallWindow];
}

// The question and buttons for the number in the field, before a call.
- (void)updateCallWindow
{
    if (self.callWindow == nil || self.callStarting || !self.callHangUpButton.hidden)
        return;

    NSString *phone = [NSUserDefaults.standardUserDefaults stringForKey:DialingPhoneKey] ?: @"";
    NSString *typed = [self.callNumberField.stringValue stringByTrimmingCharactersInSet:
        NSCharacterSet.whitespaceAndNewlineCharacterSet];
    const std::string cleaned = FritzBoxDialer::cleanNumber(typed.UTF8String ?: "");
    NSString *number = NSFromStd(cleaned);

    const BOOL setUp = phone.length > 0;
    self.callSetupButton.hidden = setUp;
    self.callButton.hidden = !setUp;
    self.callCloseButton.frame = setUp
        ? NSMakeRect(self.callButton.frame.origin.x - 126, 12, 120, 30)
        : NSMakeRect(self.callSetupButton.frame.origin.x - 126, 12, 120, 30);
    self.callButton.enabled = setUp && !cleaned.empty();
    // Return presses whichever of the two is shown.
    self.callButton.keyEquivalent = setUp ? @"\r" : @"";
    self.callSetupButton.keyEquivalent = setUp ? @"" : @"\r";

    if (!setUp)
    {
        self.callQuestionLabel.stringValue =
            L("Dialing is not set up yet. Set it up to call through the FRITZ!Box.");
        return;
    }

    if (typed.length == 0)
    {
        self.callQuestionLabel.stringValue = L("Enter a phone number.");
        return;
    }
    if (cleaned.empty())
    {
        self.callQuestionLabel.stringValue =
            NSFromStd(FritzBoxDialer::describe(FritzBoxDialer::Error::InvalidNumber));
        return;
    }

    NSString *name = [self getContactNameByPhoneNumber:number];
    NSString *who = name.length > 0 ? [NSString stringWithFormat:@"%@ (%@)", name, number] : number;
    self.callQuestionLabel.stringValue = LF2("Call %1 on \"%2\"?", who, phone);
}

- (void)startCall:(id)sender
{
    (void)sender;
    if (self.callStarting)
        return;
    NSString *phone = [NSUserDefaults.standardUserDefaults stringForKey:DialingPhoneKey] ?: @"";
    const std::string number = FritzBoxDialer::cleanNumber(self.callNumberField.stringValue.UTF8String ?: "");
    if (phone.length == 0 || number.empty())
        return;

    const unsigned long generation = ++callGeneration;
    const std::string phoneName = phone.UTF8String ?: "";
    self.callStarting = YES;
    self.callHangUpRequested = NO;
    self.callConnected = NO;
    callWatch.request_stop();
    self.callNumberField.editable = NO;
    self.callNumberField.enabled = NO;
    self.callButton.enabled = NO;
    // Hang Up stays usable while the box starts the call (or waits for a
    // confirmation on the box); it then ends the call once it has started.
    self.callHangUpButton.hidden = NO;
    self.callHangUpButton.enabled = YES;
    self.callCloseButton.title = L("Close");
    self.callStatusLabel.stringValue = L("Starting the call...");

    AppDelegate *app = self;
    const FritzBoxDialer::StatusCallback statusCallback = [app, generation](const std::string& message) {
        NSString *text = NSFromStd(message);
        dispatch_async(dispatch_get_main_queue(), ^{
            if (generation == app->callGeneration)
                app.callStatusLabel.stringValue = text;
        });
    };

    dispatch_async(callQueue, ^{
        const auto stored = CredentialStore::load();
        NSString *message = nil;
        BOOL notSetUp = NO;
        BOOL started = NO;
        // Opened before dialing, so the box's report of the call is not missed.
        auto monitor = std::shared_ptr<CallMonitor>();
        if (stored.status == CredentialStore::Status::NotFound)
        {
            notSetUp = YES;
        }
        else if (stored.status == CredentialStore::Status::Failed)
        {
            message = KeychainError(stored.detail);
        }
        else
        {
            FritzBox box;
            if (box.isDetected())
            {
                monitor = std::make_shared<CallMonitor>(box.getIp());
                if (!monitor->connect())
                    monitor.reset(); // The call monitor is off (#96*5* turns it on).
            }
            FritzBoxDialer dialer(box);
            dialer.setCredentials(stored.login.username, stored.login.password);
            dialer.setStatusCallback(statusCallback);
            const auto result = dialer.dial(number, phoneName);
            started = result.ok();
            message = started
                ? LF2(FritzBoxDialer::callStartedText(phoneName), NSFromStd(phoneName), NSFromStd(number))
                : NSFromStd(FritzBoxDialer::describe(result.error));
            if (started && !monitor)
                // Without the call monitor FritzMonitor cannot tell when the
                // call is answered, and Hang Up no longer works then.
                message = [NSString stringWithFormat:@"%@\n%@", message,
                    L("Once the call is answered, hang up on your phone to end it.")];
            if (!started)
                NSLog(@"Dialing failed: %s", result.detail.c_str());
        }
        dispatch_async(dispatch_get_main_queue(), ^{
            app.callStarting = NO;
            if (generation != app->callGeneration)
                return;
            if (notSetUp)
            {
                // The login is gone from the keychain: set up again.
                [NSUserDefaults.standardUserDefaults removeObjectForKey:DialingPhoneKey];
                app.callHangUpButton.hidden = YES;
                app.callNumberField.editable = YES;
                app.callNumberField.enabled = YES;
                app.callStatusLabel.stringValue = @"";
                [app updateCallWindow];
                return;
            }
            app.callStatusLabel.stringValue = message;
            if (!started)
            {
                // Let the user fix the number or try again.
                app.callHangUpButton.hidden = YES;
                app.callNumberField.editable = YES;
                app.callNumberField.enabled = YES;
                app.callButton.enabled = YES;
                return;
            }
            if (app.callHangUpRequested)
            {
                app.callHangUpRequested = NO;
                [app hangUpCall:nil];
                return;
            }
            if (monitor)
            {
                app->callWatch = std::jthread([app, monitor, number, generation](std::stop_token stop) {
                    monitor->watch(stop, number, [app, generation](CallMonitor::CallState state) {
                        dispatch_async(dispatch_get_main_queue(), ^{
                            [app callStateChanged:state generation:generation];
                        });
                    });
                });
            }
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(CallWindowCloseDelay * NSEC_PER_SEC)),
                           dispatch_get_main_queue(), ^{
                // A call in progress keeps the window open until it ends.
                if (generation == app->callGeneration && !app.callStarting && !app.callConnected)
                    [app.callWindow close];
            });
        });
    });
}

// What the call monitor saw of the started call.
- (void)callStateChanged:(CallMonitor::CallState)state generation:(unsigned long)generation
{
    if (generation != callGeneration)
        return;
    if (state == CallMonitor::CallState::Answered)
    {
        // The dial helper cannot end a connected call.
        self.callConnected = YES;
        self.callHangUpButton.enabled = NO;
        self.callStatusLabel.stringValue = L("The call is connected. Hang up on your phone to end it.");
    }
    else if (state == CallMonitor::CallState::Ended)
    {
        self.callConnected = NO;
        self.callHangUpButton.enabled = NO;
        self.callStatusLabel.stringValue = L("The call has ended.");
        AppDelegate *app = self;
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(CallEndedCloseDelay * NSEC_PER_SEC)),
                       dispatch_get_main_queue(), ^{
            if (generation == app->callGeneration)
                [app.callWindow close];
        });
    }
}

- (void)hangUpCall:(id)sender
{
    (void)sender;
    if (self.callStarting)
    {
        // Hang up as soon as the box has started the call.
        self.callHangUpRequested = YES;
        self.callHangUpButton.enabled = NO;
        return;
    }

    const unsigned long generation = callGeneration;
    self.callHangUpButton.enabled = NO;
    AppDelegate *app = self;
    dispatch_async(callQueue, ^{
        const auto stored = CredentialStore::load();
        FritzBoxDialer::Result result{FritzBoxDialer::Error::MissingLogin, "no stored login"};
        if (stored.status == CredentialStore::Status::Ok)
        {
            FritzBox box;
            FritzBoxDialer dialer(box);
            dialer.setCredentials(stored.login.username, stored.login.password);
            result = dialer.hangUp();
        }
        NSString *message = result.ok() ? L("The call was hung up.")
                                        : NSFromStd(FritzBoxDialer::describe(result.error));
        dispatch_async(dispatch_get_main_queue(), ^{
            if (generation != app->callGeneration)
                return;
            if (app.callConnected)
                return; // Answered meanwhile: the call window says so.
            app.callStatusLabel.stringValue = message;
            if (!result.ok())
                app.callHangUpButton.enabled = YES;
        });
    });
}

- (void)closeCallWindow:(id)sender
{
    (void)sender;
    [self.callWindow close];
}

- (void)setUpDialingFromCall:(id)sender
{
    (void)sender;
    // Let the Dialing window come up above the call window; the call window
    // stays open and offers Call once dialing is saved.
    self.callWindow.level = NSNormalWindowLevel;
    [self openDialing:nil];
}

- (void)updatePhoneLinksItem
{
    NSURL *handler = [NSWorkspace.sharedWorkspace URLForApplicationToOpenURL:[NSURL URLWithString:@"tel:"]];
    NSString *handlerId = handler != nil ? [NSBundle bundleWithURL:handler].bundleIdentifier : nil;
    const BOOL isDefault = handlerId != nil &&
        [handlerId isEqualToString:NSBundle.mainBundle.bundleIdentifier];
    self.phoneLinksItem.state = isDefault ? NSControlStateValueOn : NSControlStateValueOff;
    if (@available(macOS 12.0, *))
        self.phoneLinksItem.hidden = NO;
    else
        self.phoneLinksItem.hidden = YES;
}

- (void)useForPhoneLinks:(id)sender
{
    (void)sender;
    [self updatePhoneLinksItem];

    // macOS asks the user to confirm the change.
    if (@available(macOS 12.0, *))
    {
        // Switched on: hand phone links back to FaceTime (or, without it, to
        // another app that takes them).
        NSURL *target = NSBundle.mainBundle.bundleURL;
        if (self.phoneLinksItem.state == NSControlStateValueOn)
        {
            target = [NSWorkspace.sharedWorkspace URLForApplicationWithBundleIdentifier:@"com.apple.FaceTime"];
            if (target == nil)
            {
                NSString *ownId = NSBundle.mainBundle.bundleIdentifier;
                for (NSURL *candidate in [NSWorkspace.sharedWorkspace
                         URLsForApplicationsToOpenURL:[NSURL URLWithString:@"tel:"]])
                {
                    if (![[NSBundle bundleWithURL:candidate].bundleIdentifier isEqualToString:ownId])
                    {
                        target = candidate;
                        break;
                    }
                }
            }
            if (target == nil)
                return; // No other app takes phone links.
        }

        const BOOL turningOn = self.phoneLinksItem.state != NSControlStateValueOn;
        AppDelegate *app = self;
        [NSWorkspace.sharedWorkspace setDefaultApplicationAtURL:target
                                          toOpenURLsWithScheme:@"tel"
                                             completionHandler:^(NSError *error)
        {
            dispatch_async(dispatch_get_main_queue(), ^{
                [app updatePhoneLinksItem];
                if (error == nil)
                    return;
                // Keeping the current app in macOS's question is no error.
                const BOOL cancelled =
                    ([error.domain isEqualToString:NSCocoaErrorDomain] && error.code == NSUserCancelledError) ||
                    ([error.domain isEqualToString:NSOSStatusErrorDomain] && error.code == -128 /* userCanceledErr */);
                if (cancelled)
                    return;
                NSLog(@"Could not set the tel: handler: %@", error);
                NSAlert *alert = [[NSAlert alloc] init];
                alert.messageText = turningOn ? L("Could not make FritzMonitor the app for phone links")
                                              : L("Could not give phone links back to FaceTime");
                alert.informativeText = error.localizedDescription;
                [alert addButtonWithTitle:L("OK")];
                [NSApp activateIgnoringOtherApps:YES];
                [alert runModal];
            });
        }];
    }
}

- (void)quitApplication:(id)sender
{
    (void)sender;
    [NSApp terminate:nil];
}

- (void)applicationWillTerminate:(NSNotification *)notification
{
    (void)notification;
    // Waits for a running dialing task.
    dialingStop.request_stop();
    if (dialingQueue != nil)
        dispatch_sync(dialingQueue, ^{});
    if (callQueue != nil)
        dispatch_sync(callQueue, ^{});
    callWatch.request_stop();
    if (callWatch.joinable())
        callWatch.join();
    ++monitorGeneration;
    if (!configuring)
        monitorThread.request_stop();
    if (setupThread.joinable())
        setupThread.join();
    if (monitorThread.joinable())
        monitorThread.join();
}

@end

int main(int argc, const char *argv[])
{
    (void)argc;
    (void)argv;

    @autoreleasepool
    {
        [NSApplication sharedApplication];

        // Use the first language in System Settings that FritzMonitor has a
        // translation for (or its per-app language), otherwise English.
        std::vector<std::string> preferredLanguages;
        for (NSString *tag in NSLocale.preferredLanguages)
            preferredLanguages.emplace_back(tag.UTF8String ?: "");
        Localization::selectLanguage(preferredLanguages);

        // Run as a menu bar utility without a Dock icon.
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];

        AppDelegate *delegate = [[AppDelegate alloc] init];
        [NSApp setDelegate:delegate];

        [NSApp run];
    }

    return 0;
}