// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once
#include "AudioLink.h"
#include <QJsonArray>
#include <QMap>

class AudioSession final : public QObject
{
public:
  explicit AudioSession(QObject *parent);
  ~AudioSession() override;
  bool supported() const;
  void discover();
  void reset();
  void leave(const QString &session);
  void identify(const QString &session, const QString &peer, QJsonObject requests);
  void select(const QString &kind, const QString &device, bool server);
  void approve(const QString &session, const QString &kind, const QString &id, bool allow, const QString &pem);
  void reconcile(const QString &host, const QJsonObject &tickets);
  QJsonObject state() const;
  QJsonObject identity() const { return m_requests; }
  QJsonObject tickets() const { return m_tickets; }
  QJsonObject offers() const;
  QJsonObject peerSources() const;
  std::function<void()> changed;
  std::function<void(QString, QJsonObject)> metrics;
  std::function<void(QString, QString)> error;
  std::function<void(QString)> activated;
private:
  QString routeFor(const QString &session, const QString &kind) const;
  struct Approval {
    QString requestId, sourceId, device, pem;
    int delayMs = 500;
    QTimer *retry = nullptr;
    QString epoch;
    int retries = 0;
    QElapsedTimer interruption;
  };
  QMap<QString, Approval> m_approvals;
  void close(const QString &key);
  void closeTransport(const QString &key);
  void startApproved(const QString &key);
  void retryApproved(const QString &key, const QString &reason);
  AudioLink *create(const QString &key, const QString &kind, const QString &device, const QString &session, QProcess *warmSpeaker = nullptr, int graceMs = 0);
  void parkSpeaker();
  QProcess *releaseParkedSpeaker();
  void discardParkedSpeaker();
  QString m_speakerEpoch;
  QProcess *m_parkedSpeaker = nullptr;
  QTimer m_speakerGrace;
  QString m_program;
  QJsonArray m_devices;
  QJsonObject m_halUpdate;
#ifdef Q_OS_LINUX
  bool m_virtual = true;
#else
  bool m_virtual = false;
#endif
  QJsonObject m_selected, m_requests, m_peers, m_tickets, m_sessions, m_active;
  QMap<QString, AudioLink *> m_links, m_relays;
  QJsonObject m_sources, m_consumedTokens;
  QProcess m_discovery;
};
