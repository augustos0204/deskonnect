// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "../native/audio/AudioSession.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QThread>
#include <cassert>

static void until(std::function<bool()> ready)
{
  QElapsedTimer deadline;
  deadline.start();
  while (!ready() && !deadline.hasExpired(3000)) {
    QCoreApplication::processEvents();
    QThread::msleep(5);
  }
  assert(ready());
}
int main(int argc, char **argv)
{
  QCoreApplication app(argc, argv);
  assert(argc == 2);
  QTemporaryDir dir;
  qputenv("DK_AUDIO_TEST_DIR", dir.path().toUtf8());
  AudioSession server(&app), provider(&app), receiver(&app);
  receiver.discover();
  until([&] { return receiver.state().value("virtual").toBool(); });
  provider.discover();
  until([&] { return !provider.state().value("devices").toArray().isEmpty(); });
  provider.select("microphone", "31", false);
  const auto source = provider.identity().value("microphone").toObject().value("id").toString();
  receiver.select("microphone", "peer:" + source, false);
  const auto request = receiver.identity().value("microphone").toObject().value("id").toString();
  server.identify("a", "Sender", provider.identity());
  server.identify("b", "Receiver", receiver.identity());
  server.approve("b", "microphone", source, true, argv[1]);
  assert(server.tickets().isEmpty());
  server.approve("b", "microphone", request, true, argv[1]);
  const auto tickets = server.tickets();
  assert(tickets.size() == 2);
  assert(!QFile::exists(dir.filePath("started")));
  provider.reconcile("127.0.0.1", tickets.value("a").toObject());
  receiver.reconcile("127.0.0.1", tickets.value("b").toObject());
  until([&] { return QFileInfo(dir.filePath("pcm")).size() >= 4096; });
  assert(server.state().value("routes").toArray().at(0).toObject().value("active").toBool());
  // Lose only the media connection; the authenticated control sessions stay up.
  receiver.reconcile("127.0.0.1", {});
  until([&] { return server.tickets().value("a").toObject().value("microphone").toObject().value("retrying").toBool(); });
  assert(server.state().value("routes").toArray().first().toObject().value("reconnecting").toBool());
  until([&] { return server.tickets().value("a").toObject().value("microphone").toObject().contains("token"); });
  const auto renewed = server.tickets();
  assert(renewed != tickets);
  provider.reconcile("127.0.0.1", renewed.value("a").toObject());
  receiver.reconcile("127.0.0.1", renewed.value("b").toObject());
  until([&] { return server.state().value("routes").toArray().first().toObject().value("active").toBool(); });
  server.identify("a", "Sender", {});
  assert(server.tickets().isEmpty() && server.state().value("routes").toArray().isEmpty());
  until([&] { return receiver.state().value("active").toObject().isEmpty(); });
  server.approve("b", "microphone", request, true, argv[1]);
  assert(server.tickets().isEmpty());
  int extraErrors = 0;
  receiver.error = [&](QString, QString) { ++extraErrors; };
  receiver.reconcile("127.0.0.1", renewed.value("b").toObject());
  server.identify("a", "Sender", provider.identity());
  server.approve("b", "microphone", request, true, argv[1]);
  const auto fresh = server.tickets();
  assert(fresh.size() == 2 && fresh != tickets);
  provider.reconcile("127.0.0.1", fresh.value("a").toObject());
  receiver.reconcile("127.0.0.1", fresh.value("b").toObject());
  until([&] { return receiver.state().value("active").toObject().value("microphone").toBool(); });
  assert(extraErrors == 0);
  // Selecting the server requests its default speaker without preselecting hardware.
  receiver.select("speaker", "remote", false);
  server.identify("b", "Receiver", receiver.identity());
  const auto speaker = receiver.identity().value("speaker").toObject().value("id").toString();
  assert(server.offers().value("speaker").toBool());
  assert(server.state().value("selected").toObject().value("speaker").isUndefined());
  assert(!server.tickets().value("b").toObject().contains("speaker"));
  server.approve("b", "speaker", speaker, true, argv[1]);
  assert(server.state().value("selected").toObject().value("speaker") == "default");
  assert(server.tickets().value("b").toObject().contains("speaker"));
  receiver.reconcile("127.0.0.1", server.tickets().value("b").toObject());
  until([&] { return receiver.state().value("active").toObject().value("speaker").toBool(); });
  auto grant = [&] { return server.tickets().value("b").toObject().value("speaker").toObject(); };
  auto speakerPid = [&] {
    QFile pid(dir.filePath("virtual-speaker.pid"));
    assert(pid.open(QIODevice::ReadOnly));
    return pid.readAll();
  };
  const auto originalPid = speakerPid();
  std::vector<qint64> recovery;
  server.metrics = [&](QString key, QJsonObject stats) {
    if (key == "speaker/b" && stats.contains("recoveryMs")) recovery.push_back(stats.value("recoveryMs").toInteger());
  };
  auto interruptMedia = [&] {
    QFile fault(dir.filePath("fail-speaker"));
    assert(fault.open(QIODevice::WriteOnly));
    fault.close();
    until([&] { return grant().value("retrying").toBool(); });
    receiver.reconcile("127.0.0.1", server.tickets().value("b").toObject());
    assert(receiver.state().value("speakerRecovering").toBool());
  };
  for (int i = 0; i < 20; ++i) {
    auto token = grant().value("token");
    interruptMedia();
    until([&] { return grant().contains("token"); });
    assert(token != grant().value("token"));
    receiver.reconcile("127.0.0.1", server.tickets().value("b").toObject());
    until([&] { return int(recovery.size()) == i + 1; });
    assert(speakerPid() == originalPid);
  }
  std::sort(recovery.begin(), recovery.end());
  fprintf(stderr, "20 media interruptions; renewed without approval, same speaker PID; p95=%lld ms\n",
          static_cast<long long>(recovery[18]));
  interruptMedia();
  server.approve("b", "speaker", speaker, false, argv[1]);
  for (const auto &route : server.state().value("routes").toArray())
    assert(route.toObject().value("kind") != "speaker");
  receiver.reconcile("127.0.0.1", server.tickets().value("b").toObject());
  assert(!receiver.state().value("speakerRecovering").toBool());
  QElapsedTimer wait;
  wait.start();
  until([&] { return wait.elapsed() > 700; });
  assert(!server.tickets().value("b").toObject().contains("speaker"));
  // Leaving the control session during recovery invalidates the grant even if
  // the same name and request reappear under a new connection.
  server.approve("b", "speaker", speaker, true, argv[1]);
  receiver.reconcile("127.0.0.1", server.tickets().value("b").toObject());
  until([&] { return receiver.state().value("active").toObject().value("speaker").toBool(); });
  receiver.reconcile("127.0.0.1", {});
  until([&] { return grant().value("retrying").toBool(); });
  server.leave("b");
  server.identify("c", "Receiver", receiver.identity());
  wait.restart();
  until([&] { return wait.elapsed() > 700; });
  assert(server.tickets().isEmpty() && server.state().value("routes").toArray().isEmpty());
  server.select("speaker", "", true);
  assert(!server.tickets().value("b").toObject().contains("speaker"));
  receiver.reset();
  assert(receiver.identity().isEmpty());
}
