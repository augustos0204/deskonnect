// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#pragma once
#include <QElapsedTimer>
#include <QMap>
#include <QPointer>
#include <QSslSocket>
#include <QUdpSocket>
#include <functional>
#include <array>

struct srtp_ctx_t_;

// One unidirectional PCM stream. TLS remains the authenticated control channel.
// TCP copies and SRTP packets use the same sequence space across path changes.
class SrtpMedia final {
public:
  explicit SrtpMedia(int blockBytes);
  ~SrtpMedia();
  quint16 bind(const QHostAddress &peer);
  bool configure(QSslSocket *control, quint16 port, const QByteArray &key, bool sending, bool repair);
  bool write(const QByteArray &pcm);
  bool readControl();
  void flush();
  std::function<void(const QByteArray &)> deliver;
  QString transport() const;
  quint64 repairsSent = 0, repairsRecovered = 0;
  qint64 peerLostBlocks = -1;
  quint64 lostBlocks = 0;
  quint64 udpBlocks = 0;
  quint64 tlsBlocks = 0;
private:
  void receiveUdp();
  void feedback(char type, quint16 seq);
  std::array<QByteArray, 4> recent; // Last 20 ms, shared storage with the outgoing PCM.
  bool canRepair = false;
  qint64 requested = -1, lastRequest = -1000, lastRepair = -1000, lastUdpSend = -1000;
  void enqueue(quint16 sequence, QByteArray block);
  bool udpHealthy() const;
  const int blockBytes;
  QUdpSocket socket;
  QPointer<QSslSocket> tls;
  quint16 peerPort = 0;
  srtp_ctx_t_ *context = nullptr;
  QElapsedTimer clock;
  qint64 confirmed = -1000, lastAck = -1000, gapSince = -1;
  bool source = false, lastMediaUdp = false;
  quint64 nextSend = 0;
  qint64 expected = 0;
  QMap<qint64, QByteArray> pending;
};
