// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "AudioLink.h"
#include <QCoreApplication>
#include <QFile>
#include <QSaveFile>
#include <QJsonDocument>
#include <QMap>
#include <QUdpSocket>
#include <QElapsedTimer>
#include <QProcess>
#include <QtEndian>
#include <srtp2/srtp.h>
#include "PcmQueue.h"

static QByteArray readFile(const QString &path) {
  QFile f(path);
  if (!f.open(QIODevice::ReadOnly)) qFatal("Cannot read benchmark file");
  return f.readAll();
}

int main(int argc, char **argv) {
  QCoreApplication app(argc, argv);
  if (argc != 4) return 64;
  const bool udp = QString(argv[1]) == "C", source = QString(argv[2]) == "send";
  const QString host = argv[3], helper = "/test/endpoint.py";
  const QString work = qEnvironmentVariable("WORK");
  AudioLink link("speaker", source ? "" : "default", helper, &app);
  QProcess worker;
  QUdpSocket socket;
  QElapsedTimer clock;
  clock.start();
  QTimer reorder;
  srtp_t crypto{};
  quint16 seq = 0;
  int expected = 0;
  QMap<int, QByteArray> packets;
  qint64 gapSince = -1;
  PcmQueue playout(2);
  const auto play = [&] {
    while (!packets.isEmpty()) {
      if (packets.firstKey() != expected) {
        if (gapSince < 0) gapSince = clock.elapsed();
        if (clock.elapsed() - gapSince < 10 && packets.size() < 8) break;
      }
      expected = packets.firstKey() + 1;
      playout.append(packets.take(packets.firstKey()));
      gapSince = -1;
    }
    playout.drain([&] { return worker.bytesToWrite(); }, [&](const QByteArray &block) { return worker.write(block); }, true);
  };
  QByteArray pending;
  if (udp) {
    auto key = readFile(work + "/key.bin");
    if (key.size() != 30 || srtp_init() != srtp_err_status_ok) return 2;
    srtp_policy_t policy{};
    srtp_crypto_policy_set_aes_cm_128_hmac_sha1_80(&policy.rtp);
    srtp_crypto_policy_set_aes_cm_128_hmac_sha1_80(&policy.rtcp);
    policy.ssrc = {ssrc_specific, 42};
    policy.key = reinterpret_cast<uint8_t *>(key.data());
    policy.window_size = 128;
    if (srtp_create(&crypto, &policy) != srtp_err_status_ok) return 2;
    if (source) {
      QObject::connect(&worker, &QProcess::readyReadStandardOutput, [&] {
        pending += worker.readAllStandardOutput();
        while (pending.size() >= 960) {
          QByteArray packet(12 + 960 + SRTP_MAX_TRAILER_LEN, '\0');
          packet[0] = char(0x80); packet[1] = 96;
          qToBigEndian(seq, packet.data() + 2);
          qToBigEndian(quint32(seq) * 240, packet.data() + 4);
          qToBigEndian(quint32(42), packet.data() + 8);
          ++seq;
          memcpy(packet.data()+12, pending.constData(), 960);
          pending.remove(0, 960);
          int n = 972;
          if (srtp_protect(crypto, packet.data(), &n) != srtp_err_status_ok ||
              socket.writeDatagram(packet.constData(), n, QHostAddress(host), 15120) != n) app.exit(3);
        }
      });
    } else {
      if (!socket.bind(QHostAddress::AnyIPv4, 15120)) return 3;
      QObject::connect(&socket, &QUdpSocket::readyRead, [&] {
        while (socket.hasPendingDatagrams()) {
          QByteArray packet(2048, '\0');
          int n = socket.readDatagram(packet.data(), packet.size());
          if (n < 12 || srtp_unprotect(crypto, packet.data(), &n) != srtp_err_status_ok || n != 972) continue;
          const int serial = qFromBigEndian<quint16>(packet.constData()+2);
          if (serial >= expected) packets.insert(serial, packet.mid(12, 960));
        }
        play();
      });
      QObject::connect(&reorder, &QTimer::timeout, play);
      reorder.start(5);
    }
    worker.start(helper, {source ? "virtual-speaker" : "speaker"});
    if (!worker.waitForStarted()) return 4;
  } else {
    link.failed = [&](QString e) { qWarning("%s", qPrintable(e)); app.exit(5); };
    if (source) {
      auto ticket = QJsonDocument::fromJson(readFile(work + "/ticket")).object();
      if (qEnvironmentVariable("BENCH_PROFILE") == "repair-off") ticket.remove("repair");
      if (QString(argv[1]) == "B") ticket.remove("srtp");
      if (!link.dial(host, ticket)) return 5;
    } else {
      auto ticket = link.listen(work + "/tls.pem");
      if (ticket.isEmpty()) return 5;
      QSaveFile out(work + "/ticket");
      if (!out.open(QIODevice::WriteOnly)) return 5;
      out.write(QJsonDocument(ticket).toJson()); out.commit();
    }
  }
  QTimer poll;
  QObject::connect(&poll, &QTimer::timeout, [&] { if (QFile::exists(work + "/done")) app.quit(); });
#ifdef DK_PRODUCTION
  QFile pathLog(work + "/path-" + argv[2]);
  if (QString(argv[1]) == "D") {
    if (!pathLog.open(QIODevice::WriteOnly)) return 7;
    QObject::connect(&poll, &QTimer::timeout, [&] {
      pathLog.write(link.metrics().value("transport").toString().toUtf8()+"\n");
      pathLog.flush();
    });
  }
#endif
  poll.start(50);
  QTimer::singleShot((qEnvironmentVariableIntValue("SECONDS_RUN")+12)*1000, &app, [&] { app.exit(6); });
  int status = app.exec();
#ifdef DK_PRODUCTION
  if (QString(argv[1]) == "D") {
    QFile stats(work + "/stats-" + argv[2]);
    if (!stats.open(QIODevice::WriteOnly)) return 8;
    stats.write(QJsonDocument(link.metrics()).toJson());
  }
#endif
  if (udp) { worker.kill(); worker.waitForFinished(); srtp_dealloc(crypto); srtp_shutdown(); }
  return status;
}
