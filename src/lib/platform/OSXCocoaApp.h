/*
 * Deskflow -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2013 - 2016 Synergy App Ltd
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

// Keep AppKit on the main thread while the command owns its IPC event loop.
int runCocoaApp(int argc, char **argv, int (*command)(int, char **));
