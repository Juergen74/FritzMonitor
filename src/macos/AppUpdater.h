#pragma once

#import <AppKit/AppKit.h>

// Looks for new versions on the update site once a day and installs them, using
// Sparkle. Builds without a public key (updates/README.md) never check, and their
// menu item stays hidden.
@interface AppUpdater : NSObject

// The menu item becomes "Check for Updates...", or names the version while a new
// one is waiting.
- (instancetype)initWithMenuItem:(NSMenuItem *)menuItem;

// Opens the update window if the clicked notification was about an update.
- (void)handleClickOnNotification:(NSString *)identifier;

@end
