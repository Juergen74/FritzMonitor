// Compiled with ARC, unlike main.mm (see CMakeLists.txt).

#import "AppUpdater.h"

#include "Localization.h"

#import <Sparkle/Sparkle.h>
#import <UserNotifications/UserNotifications.h>

#include <string>

static NSString *const UpdateNotification = @"FritzMonitorUpdate";

static NSString *Text(const std::string& text)
{
    return [NSString stringWithUTF8String:text.c_str()] ?: @"";
}

@interface AppUpdater () <SPUStandardUserDriverDelegate>
@end

@implementation AppUpdater
{
    SPUStandardUpdaterController *controller;
    NSMenuItem *menuItem;
}

- (instancetype)initWithMenuItem:(NSMenuItem *)item
{
    self = [super init];
    if (self == nil)
        return nil;

    menuItem = item;
    menuItem.title = Text(Localization::tr("Check for Updates..."));
    NSString *publicKey = [NSBundle.mainBundle objectForInfoDictionaryKey:@"SUPublicEDKey"];
    menuItem.hidden = publicKey.length == 0;
    if (publicKey.length == 0)
        return self;

    controller = [[SPUStandardUpdaterController alloc] initWithStartingUpdater:YES
                                                              updaterDelegate:nil
                                                           userDriverDelegate:self];
    menuItem.target = controller;
    menuItem.action = @selector(checkForUpdates:);
    return self;
}

- (void)handleClickOnNotification:(NSString *)identifier
{
    if (![identifier isEqualToString:UpdateNotification])
        return;
    dispatch_async(dispatch_get_main_queue(), ^{
        [self->controller checkForUpdates:nil];
    });
}

// A menu bar app's window would open behind the others, or in the middle of
// someone's work. Updates found by the daily check are announced with a
// notification and in the menu instead; either opens Sparkle's window.
- (BOOL)supportsGentleScheduledUpdateReminders
{
    return YES;
}

- (BOOL)standardUserDriverShouldHandleShowingScheduledUpdate:(SUAppcastItem *)update
                                          andInImmediateFocus:(BOOL)immediateFocus
{
    (void)update;
    (void)immediateFocus;
    return NO;
}

- (void)standardUserDriverWillHandleShowingUpdate:(BOOL)handleShowingUpdate
                                        forUpdate:(SUAppcastItem *)update
                                            state:(SPUUserUpdateState *)state
{
    (void)state;
    if (handleShowingUpdate)
        return;

    const std::string version = update.displayVersionString.UTF8String ?: "";
    menuItem.title = Text(Localization::format(Localization::tr("Update to %1..."), {version}));

    UNMutableNotificationContent *content = [[UNMutableNotificationContent alloc] init];
    content.title = Text(Localization::format(Localization::tr("FritzMonitor %1 is available"), {version}));
    content.body = Text(Localization::tr("Click to see what is new and install it."));
    [UNUserNotificationCenter.currentNotificationCenter
        addNotificationRequest:[UNNotificationRequest requestWithIdentifier:UpdateNotification
                                                                    content:content
                                                                    trigger:nil]
         withCompletionHandler:nil];
}

- (void)standardUserDriverDidReceiveUserAttentionForUpdate:(SUAppcastItem *)update
{
    (void)update;
    [UNUserNotificationCenter.currentNotificationCenter
        removeDeliveredNotificationsWithIdentifiers:@[UpdateNotification]];
}

- (void)standardUserDriverWillFinishUpdateSession
{
    menuItem.title = Text(Localization::tr("Check for Updates..."));
}

@end
