# SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
"""Exercise the release webview and its real AppKit window with a temporary mock controller."""

import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

bridge = r"""
#import <AppKit/AppKit.h>
#import <CoreGraphics/CoreGraphics.h>
#include <stdatomic.h>
#include <string.h>
#include <unistd.h>

static atomic_bool ready;
typedef void (*Callback)(void *, const char *, size_t);

int deskonnect_session_submit(const char *request, size_t size) {
    if (size && memmem(request, size, "snapshot", 8)) atomic_store(&ready, true);
    return 1;
}

static bool overlayVisible(CGRect display) {
    NSArray *windows = CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, kCGNullWindowID));
    for (NSDictionary *window in windows) {
        if ([window[(id)kCGWindowOwnerPID] intValue] != getpid()) continue;
        CGRect bounds;
        if ([window[(id)kCGWindowLayer] intValue] > 0 &&
            CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)window[(id)kCGWindowBounds], &bounds) &&
            CGSizeEqualToSize(display.size, bounds.size) &&
            fabs(display.origin.x-bounds.origin.x) <= 1 && fabs(display.origin.y-bounds.origin.y) <= 1) return true;
    }
    return false;
}

int deskonnect_session_run(const char *path, int reset, Callback emit, void *context) {
    for (int i = 0; i < 100 && !atomic_load(&ready); i++) usleep(100000);
    if (!atomic_load(&ready)) return 2;
    usleep(900000); // Let activation of the main desktop window settle.
    CGEventRef pointer = CGEventCreate(NULL);
    CGPoint position = CGEventGetLocation(pointer);
    CFRelease(pointer);
    CGDirectDisplayID screen;
    uint32_t count = 0;
    if (CGGetDisplaysWithPoint(position, 1, &screen, &count) || !count) return 3;
    CGRect display = CGDisplayBounds(screen);
    if (overlayVisible(display)) return 4;
    pid_t front = NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier;
    const char *show = "{\"type\":\"screenSelector\",\"value\":{\"visible\":true,\"choices\":[{\"name\":\"Studio\",\"number\":1}],\"selected\":\"Studio\"}}";
    emit(context, show, strlen(show));
    for (int i = 0; i < 50 && !overlayVisible(display); i++) usleep(100000);
    if (!overlayVisible(display)) return 5;
    if (NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier != front) return 6;
    const char *hide = "{\"type\":\"screenSelector\",\"value\":{\"visible\":false}}";
    emit(context, hide, strlen(hide));
    for (int i = 0; i < 50 && overlayVisible(display); i++) usleep(100000);
    if (overlayVisible(display)) return 7;
    const char *lock = "{\"type\":\"screenFeedback\",\"value\":{\"kind\":\"lock\",\"locked\":true}}";
    emit(context, lock, strlen(lock));
    CGRect island = CGRectMake(floor(CGRectGetMidX(display)-120), display.origin.y+40, 240, 64);
    for (int i = 0; i < 25 && !overlayVisible(island); i++) usleep(40000);
    if (!overlayVisible(island)) {
        NSLog(@"expected %@ on %@", NSStringFromRect(island), NSStringFromRect(display));
        for (NSDictionary *w in CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, kCGNullWindowID))) {
            if ([w[(id)kCGWindowOwnerPID] intValue] == getpid()) NSLog(@"test window %@ layer %@", w[(id)kCGWindowBounds], w[(id)kCGWindowLayer]);
        }
        return 8;
    }
    const char *quick = "{\"type\":\"screenFeedback\",\"value\":{\"kind\":\"switch\",\"number\":2,\"name\":\"Studio\"}}";
    emit(context, quick, strlen(quick));
    int contactY = (int)(display.origin.y + display.size.height * 0.72);
    char crossing[200];
    snprintf(crossing, sizeof(crossing), "{\"type\":\"screenFeedback\",\"value\":{\"kind\":\"crossing\",\"phase\":\"out\",\"edge\":\"right\",\"x\":%d,\"y\":%d}}",
             (int)CGRectGetMaxX(display)-1, contactY);
    emit(context, crossing, strlen(crossing));
    CGRect wave = CGRectMake(CGRectGetMaxX(display)-136, contactY-68, 136, 136);
    for (int i = 0; i < 20 && !overlayVisible(wave); i++) usleep(20000);
    if (!overlayVisible(wave)) return 9;
    for (int i = 0; i < 30 && overlayVisible(wave); i++) usleep(50000);
    if (overlayVisible(wave) || overlayVisible(island)) return 10;
    return NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier == front ? 0 : 11;
}
"""

with tempfile.TemporaryDirectory(prefix="dk-selector-") as directory:
    root = Path(directory)
    app = root / "deskonnect-desktop"
    shutil.copy2(Path(sys.argv[1]).resolve(strict=True), app)
    source = root / "controller.m"
    source.write_text(bridge)
    subprocess.run(["clang", "-dynamiclib", "-fobjc-arc", "-framework", "AppKit", "-framework", "CoreGraphics",
                    str(source), "-o", str(root / "libdeskonnect-session.dylib")], check=True)
    subprocess.run([str(app)], env=dict(os.environ, TMPDIR=directory), timeout=25, check=True)
    print("Seletor, cápsula de bordas e onda de travessia exibidos e ocultados no monitor sob o cursor, preservando o aplicativo ativo.")
