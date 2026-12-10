// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
// Run with a temporary PEM (certificate and private key) and the endpoint fixture.
#include "../native/audio/AudioLink.h"
#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>
#include <QTimer>
#include <cstdio>

int main(int argc, char **argv)
{
  QCoreApplication app(argc, argv);
  if (argc != 5) return 64;
  const QString kind = argv[3], scenario = argv[4];
  const bool live = scenario == "live";
  const QString physical = live ? qEnvironmentVariable("DK_AUDIO_PHYSICAL_SERIAL") : "physical";
  const bool serverOffers = kind == "speaker";
  QTemporaryDir dir;
  qputenv("DK_AUDIO_TEST_DIR", dir.path().toUtf8());
  AudioLink server(kind, serverOffers ? physical : "", argv[2], &app);
  AudioLink provider(kind, physical, argv[2], &app);
  AudioLink relay(kind, {}, argv[2], &app);
  const bool relayed = scenario == "relay";
  AudioLink client(kind, serverOffers || relayed ? "" : physical, argv[2], &app);
  if (scenario == "burst") qputenv("DK_AUDIO_TEST_BURST", "1");
  auto ticket = server.listen(argv[1]);
  if (ticket.isEmpty()) return 2;
  if (scenario == "legacy") ticket.remove("srtp");
  if (relayed) {
    server.relayTo(&relay, kind == "speaker");
    relay.relayTo(&server, kind == "microphone");
    const auto providerTicket = relay.listen(argv[1]);
    if (!provider.dial("127.0.0.1", providerTicket)) return 2;
  }
  if (scenario == "pin") ticket.insert("pin", QString(64, '0'));
  if (scenario == "token") ticket.insert("token", QString(32, '0'));
  int active = 0;
  provider.active = relay.active = client.active = server.active = [&] { if (++active == 2 && live) { puts("active"); fflush(stdout); } };
  provider.failed = relay.failed = server.failed = client.failed = [&](QString reason) {
    fprintf(stderr, "%s\n", qPrintable(reason));
    app.exit((scenario == "pin" || scenario == "token") && !active && !QFile::exists(dir.filePath("started")) ? 0 : 3);
  };
  if (!client.dial("127.0.0.1", ticket)) return 4;
  QTimer poll;
  QObject::connect(&poll, &QTimer::timeout, &app, [&] {
    QFile f(dir.filePath("pcm"));
    if (!f.open(QIODevice::ReadOnly) || f.size() < 4096) return;
    const auto stats = client.metrics();
    if (scenario == "burst") {
      const auto delivered = stats.value("deliveredBlocks").toInteger();
      const auto dropped = stats.value("droppedBlocks").toInteger();
      if (delivered + dropped < 240) return;
      fprintf(stderr, "burst %s: delivered=%lld dropped=%lld\n", qPrintable(kind),
              static_cast<long long>(delivered), static_cast<long long>(dropped));
      app.exit(active == 2 && stats.value("udpBlocks").toInteger() > 0 && dropped == 0 ? 0 : 8);
      return;
    }
    if (scenario == "legacy" && stats.value("transport") != "TLS/TCP") { app.exit(7); return; }
    if ((scenario == "ok" || relayed) && stats.value("udpBlocks").toInteger() < 4) return;
    const auto bytes = f.read(4096);
    app.exit((((scenario == "ok" || scenario == "legacy") && active == 2) || (relayed && active == 4)) && bytes == QByteArray::fromHex("00100008").repeated(1024) ? 0 : 5);
  });
  if (!live) poll.start(20);
  QTimer::singleShot(8000, &app, [&] { app.exit(6); });
  return app.exec();
}
