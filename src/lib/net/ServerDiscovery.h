/*
 * SPDX-FileCopyrightText: (C) 2026 Deskflow Developers
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#pragma once

#include <QHostAddress>
#include <QJsonArray>
#include <QJsonObject>
#include <QTimer>

class QUdpSocket;

namespace deskflow::discovery {

// The sender address comes from the UDP envelope, never from advertised metadata.
QJsonObject parseAnnouncement(const QByteArray &payload, const QHostAddress &sender);
// Collect a fresh snapshot from sockets already bound for reception.
QJsonArray collectAnnouncements(const QList<QUdpSocket *> &sockets, int timeoutMs);
QJsonObject discover(int timeoutMs = 2200);

class ServerAdvertisement
{
public:
  void start(const QHostAddress &boundAddress, const QString &name, int port, const QString &protocol, bool tls);
  void stop();

private:
  // Lives on the Qt main thread; start/stop may be requested by the core worker.
  QTimer m_timer;
};

} // namespace deskflow::discovery
