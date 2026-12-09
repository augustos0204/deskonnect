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
  server.identify("a", "Sender", {});
  assert(server.tickets().isEmpty() && server.state().value("routes").toArray().isEmpty());
  until([&] { return receiver.state().value("active").toObject().isEmpty(); });
  server.approve("b", "microphone", request, true, argv[1]);
  assert(server.tickets().isEmpty());
  int extraErrors = 0;
  receiver.error = [&](QString, QString) { ++extraErrors; };
  receiver.reconcile("127.0.0.1", tickets.value("b").toObject());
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
  server.select("speaker", "", true);
  assert(!server.tickets().value("b").toObject().contains("speaker"));
  receiver.reset();
  assert(receiver.identity().isEmpty());
}
