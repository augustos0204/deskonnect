// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "SrtpMedia.h"
#include <QtEndian>
#if __has_include(<srtp2/srtp.h>)
#include <srtp2/srtp.h>
#else
#include <srtp.h>
#endif

namespace {
constexpr quint32 streamId = 1; // A new master key for every unidirectional link.
constexpr int headerBytes = 12;
}
SrtpMedia::SrtpMedia(int size) : blockBytes(size)
{
  clock.start();
  QObject::connect(&socket, &QUdpSocket::readyRead, &socket, [this] { receiveUdp(); });
}
SrtpMedia::~SrtpMedia() { if (context) srtp_dealloc(context); }
quint16 SrtpMedia::bind(const QHostAddress &peer)
{
  bool ipv4 = false;
  peer.toIPv4Address(&ipv4);
  return socket.bind(ipv4 ? QHostAddress::AnyIPv4 : QHostAddress::AnyIPv6, 0) ? socket.localPort() : 0;
}
bool SrtpMedia::configure(QSslSocket *control, quint16 port, const QByteArray &key, bool sending)
{
  static const auto initialized = srtp_init();
  if (initialized != srtp_err_status_ok || key.size() != 30) return false;
  srtp_policy_t policy{};
  srtp_crypto_policy_set_aes_cm_128_hmac_sha1_80(&policy.rtp);
  srtp_crypto_policy_set_aes_cm_128_hmac_sha1_80(&policy.rtcp);
  policy.ssrc = {ssrc_specific, streamId};
  policy.key = reinterpret_cast<uint8_t *>(const_cast<char *>(key.constData()));
  policy.window_size = 128;
  if (srtp_create(&context, &policy) != srtp_err_status_ok) return false;
  tls = control;
  peerPort = port;
  source = sending;
  return true;
}
bool SrtpMedia::udpHealthy() const { return clock.elapsed() - confirmed < 250; }
QString SrtpMedia::transport() const { return lastMediaUdp ? "SRTP/UDP" : "TLS/TCP"; }
bool SrtpMedia::write(const QByteArray &pcm)
{
  const quint16 seq = quint16(nextSend++);
  const bool healthy = udpHealthy();
  // While on TLS, duplicate one real block every 80 ms to test the UDP path.
  if (peerPort && socket.localPort() && (healthy || seq % 16 == 0)) {
    QByteArray packet(headerBytes + blockBytes + SRTP_MAX_TRAILER_LEN, '\0');
    packet[0] = char(0x80); packet[1] = 96;
    qToBigEndian(seq, packet.data()+2);
    qToBigEndian(quint32((nextSend-1)*240), packet.data()+4);
    qToBigEndian(streamId, packet.data()+8);
    memcpy(packet.data()+headerBytes, pcm.constData(), blockBytes);
    int n = headerBytes + blockBytes;
    bool ipv4 = false;
    auto address = tls->peerAddress();
    const auto v4 = address.toIPv4Address(&ipv4);
    if (ipv4) address = QHostAddress(v4);
    if (srtp_protect(context, packet.data(), &n) == srtp_err_status_ok &&
        socket.writeDatagram(packet.constData(), n, address, peerPort) == n && healthy) {
      lastMediaUdp = true;
      ++udpBlocks;
      return true;
    }
  }
  QByteArray frame(2, '\0');
  qToBigEndian(seq, frame.data());
  frame.append(pcm);
  lastMediaUdp = false;
  ++tlsBlocks;
  return tls->write(frame) == frame.size();
}
void SrtpMedia::receiveUdp()
{
  while (socket.hasPendingDatagrams()) {
    // Limit each read even when the datagram comes from an unrelated application.
    QByteArray packet(headerBytes + blockBytes + 10, '\0');
    const bool correctSize = socket.pendingDatagramSize() == packet.size();
    int n = socket.readDatagram(packet.data(), packet.size());
    if (!tls || tls->state() != QAbstractSocket::ConnectedState || !deliver || !context || source || !correctSize || n != packet.size() ||
        quint8(packet[0]) != 0x80 || packet[1] != 96 ||
        srtp_unprotect(context, packet.data(), &n) != srtp_err_status_ok || n != headerBytes + blockBytes) continue;
    const auto seq = qFromBigEndian<quint16>(packet.constData()+2);
    confirmed = clock.elapsed();
    if (confirmed - lastAck >= 40) {
      tls->write(packet.constData()+2, 2);
      lastAck = confirmed;
    }
    ++udpBlocks;
    if (qint16(seq - quint16(expected)) >= 0) lastMediaUdp = true;
    enqueue(seq, packet.mid(headerBytes, blockBytes));
  }
}
bool SrtpMedia::readControl()
{
  const int frameSize = source ? 2 : 2 + blockBytes;
  while (tls->bytesAvailable() >= frameSize) {
    auto frame = tls->read(frameSize);
    if (frame.size() != frameSize) return false;
    const auto seq = qFromBigEndian<quint16>(frame.constData());
    if (source) {
      if (quint16(nextSend - 1 - seq) < 50) confirmed = clock.elapsed();
    } else {
      ++tlsBlocks;
      if (qint16(seq - quint16(expected)) >= 0) lastMediaUdp = false;
      enqueue(seq, frame.mid(2));
    }
  }
  return true;
}
void SrtpMedia::enqueue(quint16 sequence, QByteArray block)
{
  const auto serial = expected + qint16(sequence - quint16(expected));
  if (serial < expected) return;
  pending.insert(serial, std::move(block));
  flush();
}
void SrtpMedia::flush()
{
  while (!pending.isEmpty()) {
    const auto first = pending.firstKey();
    if (first > expected) {
      if (gapSince < 0) gapSince = clock.elapsed();
      if (clock.elapsed() - gapSince < 10 && pending.size() < 8) break;
      lostBlocks += first - expected;
    }
    expected = first + 1;
    gapSince = -1;
    deliver(pending.take(first));
  }
}
