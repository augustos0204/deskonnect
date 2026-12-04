/*
 * Deskflow -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2013 - 2016 Synergy App Ltd
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#import "platform/OSXCocoaApp.h"
#import <AppKit/AppKit.h>
#include <thread>

int runCocoaApp(int argc, char **argv, int (*command)(int, char **))
{
  @autoreleasepool {
    NSApplication *application = [NSApplication sharedApplication];
    [application setActivationPolicy:NSApplicationActivationPolicyProhibited];
    int result = 1;
    std::thread worker([&] {
      @autoreleasepool {
        result = command(argc, argv);
        dispatch_async(dispatch_get_main_queue(), ^{
          [application stop:nil];
          // Wake nextEventMatchingMask even when no keyboard or mouse is attached.
          [application postEvent:[NSEvent otherEventWithType:NSEventTypeApplicationDefined
            location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:0 context:nil
            subtype:0 data1:0 data2:0] atStart:NO];
        });
      }
    });
    [application run];
    worker.join();
    return result;
  }
}
