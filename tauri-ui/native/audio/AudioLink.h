// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once
#include "PcmQueue.h"
#include "SrtpMedia.h"
#include <memory>
#include <QObject>
#include <QJsonObject>
#include <QPointer>
#include <QProcess>
#include <QSslServer>
#include <QSslSocket>
#include <QTimer>
#include <functional>

// A single approved route owns a TLS stream and a local PCM endpoint.
class AudioLink final : public QObject
{
public:
  AudioLink(QString kind, QString device, QString program, QObject *parent, QProcess *warmSpeaker = nullptr, int graceMs = 0);
  ~AudioLink() override;
  QJsonObject listen(const QString &pem);
  void allowSpeakerGrace() { m_canRetainSpeaker = true; }
  QProcess *takeVirtualSpeaker();
  bool authenticated() const { return m_authenticated; }
  bool usesLocalDevice() const { return !m_device.isEmpty(); }
  void relayTo(AudioLink *other, bool receivePcm);
  bool dial(const QString &host, const QJsonObject &ticket);
  std::function<void(QString)> failed;
  std::function<void()> active;
  std::function<void(QJsonObject)> sample;
  QJsonObject metrics() const;
private:
  void attach(QSslSocket *socket);
  void receive();
  void pumpRelay();
  void readMedia();
  void acceptPcm(const QByteArray &bytes);
  bool configureMedia(QByteArray key, quint16 peerPort);
  std::unique_ptr<SrtpMedia> m_media;
  bool m_offerSrtp = false, m_repair = false;
  void sendPcm(const QByteArray &bytes);
  void drainPcm();
  PcmQueue m_pcm;
  bool m_draining = false;
  qint64 m_deviceFrames = 0, m_missingFrames = 0;
  int m_playoutTargetMs = 0;
  bool m_deviceMeasured = false;
  QTimer m_statistics, m_playout;
  QPointer<AudioLink> m_relay;
  bool m_receivePcm = false;
  void startEndpoint();
  void stop(const QString &reason);
  QString m_kind, m_device, m_program;
  QByteArray m_token;
  QSslServer m_server;
  QPointer<QSslSocket> m_socket;
  QProcess *m_worker;
  bool m_canRetainSpeaker = false;
  QTimer m_deadline;
  bool m_peerReady = false, m_authenticated = false, m_ready = false, m_stopped = false, m_listening = false;
  bool sending() const;
};
