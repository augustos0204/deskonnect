// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once
#include <cstddef>
#include <QtGlobal>

using DesktopEvent = void (*)(void *context, const char *bytes, size_t size);
extern "C" Q_DECL_EXPORT int deskonnect_session_run(const char *executable, int resetProfile, DesktopEvent emitEvent, void *context);
extern "C" Q_DECL_EXPORT int deskonnect_session_submit(const char *bytes, size_t size);
