// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once

#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>
#include <QMutexLocker>
#include <utility>

// Values on this channel are snapshots or requests, never executable commands.
// Base64url also keeps JSON out of the local IPC line and '=' delimiters.
namespace deskonnect::layout {
constexpr uint32_t capability = 0x444b4d31; // DKM1, an optional DSOP option
constexpr int maxPayload = 32768;
inline QString encode(const QJsonObject &object)
{
  return QString::fromLatin1(QJsonDocument(object).toJson(QJsonDocument::Compact)
      .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}
inline QJsonObject decode(const QString &wire)
{
  if (wire.size() > maxPayload) return {};
  return QJsonDocument::fromJson(QByteArray::fromBase64(wire.toLatin1(), QByteArray::Base64UrlEncoding)).object();
}

// Local IPC runs on Qt's main thread; protocol reads/writes run on the core event queue.
struct Mailbox {
  QMutex mutex;
  QJsonObject snapshot;
  QJsonObject outgoing;
  QJsonObject identity;
};
inline Mailbox &mailbox() { static Mailbox box; return box; }
inline QJsonObject snapshot()
{
  auto &box = mailbox();
  QMutexLocker lock(&box.mutex);
  return box.snapshot;
}
inline QJsonObject takeMove()
{
  auto &box = mailbox();
  QMutexLocker lock(&box.mutex);
  return std::exchange(box.outgoing, {});
}
}
