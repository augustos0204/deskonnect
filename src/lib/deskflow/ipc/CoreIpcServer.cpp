/*
 * Deskflow -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025-2026 Synergy App Ltd
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "CoreIpcServer.h"
#include "LayoutChannel.h"

#include "base/Log.h"
#include "common/Constants.h"

#include <QLocalSocket>
#include <QUuid>

namespace deskflow::core::ipc {

static CoreIpcServer *s_instance = nullptr;

CoreIpcServer::CoreIpcServer(QObject *parent) : IpcServer(parent, kCoreIpcName, QStringLiteral("core"))
{
  assert(s_instance == nullptr);
  s_instance = this;
}

CoreIpcServer &CoreIpcServer::instance()
{
  assert(s_instance != nullptr);
  return *s_instance;
}

void CoreIpcServer::processCommand(QLocalSocket *clientSocket, const QString &command, const QStringList &parts)
{
  if (command == "layoutReload" && parts.size() == 2 && !QUuid(parts.at(1)).isNull()) {
    Q_EMIT layoutReloadRequested(parts.at(1));
    return;
  }
  if ((command == "layoutPublish" || command == "layoutMove" || command == "layoutIdentity") && parts.size() == 2) {
    auto &box = deskonnect::layout::mailbox();
    const auto value = deskonnect::layout::decode(parts.at(1));
    QMutexLocker lock(&box.mutex);
    if (command == "layoutIdentity") box.identity = value;
    else (command == "layoutPublish" ? box.snapshot : box.outgoing) = value;
    return;
  }
  if (command == QStringLiteral("stop")) {
    LOG_DEBUG("core ipc server got stop message");
    writeToClientSocket(clientSocket, QStringLiteral("ok"));
    broadcastCommand(QStringLiteral("bye"));
    Q_EMIT stopProcessRequested();
    return;
  }
  LOG_WARN("core ipc server got unknown command: %s", command.toUtf8().constData());
}

} // namespace deskflow::core::ipc
