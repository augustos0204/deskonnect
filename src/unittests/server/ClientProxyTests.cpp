/*
 * Deskflow -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2026 Synergy App Ltd
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "ClientProxyTests.h"

#include "../deskflow/MockEventQueue.h"
#include "deskflow/AppUtil.h"
#include "io/IStream.h"
#include "server/ClientProxy1_0.h"
#include "server/ClientProxy1_1.h"
#include "server/ClientProxy1_6.h"
#include "server/ClientProxy1_7.h"
#include "server/ClientProxy1_8.h"

#include <QtEndian>

#include <memory>
#include <string>
#include <vector>

#include <QByteArray>
#include <QTest>
#include "deskflow/ipc/LayoutChannel.h"
#include "deskflow/ipc/CoreIpcServer.h"

namespace {

class TestAppUtil : public AppUtil
{
public:
  int run() override
  {
    return 0;
  }

  std::vector<std::string> getKeyboardLayoutList() override
  {
    return {"en"};
  }

  std::string getCurrentLanguageCode() override
  {
    return "en";
  }
};

class CapturingStream : public deskflow::IStream
{
public:
  QByteArray take()
  {
    auto bytes = m_buffer;
    m_buffer.clear();
    return bytes;
  }

  void write(const void *buffer, uint32_t n) override
  {
    m_buffer.append(static_cast<const char *>(buffer), n);
  }

  void close() override
  {
  }

  QByteArray incoming;
  uint32_t read(void *target, uint32_t size) override
  {
    const auto n = std::min(qsizetype(size), incoming.size());
    memcpy(target, incoming.constData(), n);
    incoming.remove(0, n);
    return uint32_t(n);
  }

  void flush() override
  {
  }

  void shutdownInput() override
  {
  }

  void shutdownOutput() override
  {
  }

  void *getEventTarget() const override
  {
    return const_cast<CapturingStream *>(this);
  }

  bool isReady() const override
  {
    return false;
  }

  uint32_t getSize() const override
  {
    return 0;
  }

private:
  QByteArray m_buffer;
};

std::unique_ptr<ClientProxy> makeProxy(int minor, deskflow::IStream *stream, IEventQueue *events)
{
  // the 1.4 and later constructors assert the server pointer is non-null but only store it
  auto *server = reinterpret_cast<Server *>(0x1);

  std::unique_ptr<ClientProxy> proxy;
  switch (minor) {
  case 0:
    proxy = std::make_unique<ClientProxy1_0>("client", stream, events);
    break;
  case 1:
    proxy = std::make_unique<ClientProxy1_1>("client", stream, events);
    break;
  case 6:
    proxy = std::make_unique<ClientProxy1_6>("client", stream, server, events);
    break;
  case 7:
    proxy = std::make_unique<ClientProxy1_7>("client", stream, server, events);
    break;
  case 8:
    proxy = std::make_unique<ClientProxy1_8>("client", stream, server, events);
    break;
  default:
    break;
  }
  return proxy;
}

struct ProxyUnderTest
{
  MockEventQueue events;
  CapturingStream *stream = new CapturingStream;
  std::unique_ptr<ClientProxy> proxy;

  explicit ProxyUnderTest(int minor) : proxy(makeProxy(minor, stream, &events))
  {
    // drop the query-info and layout-sync messages the constructors send
    stream->take();
  }
};

const KeyID kKey = 0x61;
const KeyModifierMask kMask = 0;
const KeyButton kButton = 0x1e;
const int32_t kCount = 3;
const std::string kLang = "en";

} // namespace

void ClientProxyTests::initTestCase()
{
  // the 1.8 constructor reads the keyboard layouts through AppUtil::instance()
  static TestAppUtil appUtil;
}

// These formats are frozen because shipped third-party clients parse them byte
// for byte: Synergy 1.4 through 1.14.1 negotiate 1.4 through 1.7, Barrier and
// Input Leap negotiate 1.6, and Synergy 1.14.2 onwards and Deskflow negotiate 1.8.
void ClientProxyTests::keyDown_data()
{
  QTest::addColumn<int>("minor");
  QTest::addColumn<QByteArray>("expected");

  QTest::newRow("1.0") << 0 << "DKDN" + QByteArray::fromHex("0061 0000");
  QTest::newRow("1.1") << 1 << "DKDN" + QByteArray::fromHex("0061 0000 001e");
  QTest::newRow("1.6") << 6 << "DKDN" + QByteArray::fromHex("0061 0000 001e");
  QTest::newRow("1.7") << 7 << "DKDN" + QByteArray::fromHex("0061 0000 001e");
  QTest::newRow("1.8") << 8 << "DKDL" + QByteArray::fromHex("0061 0000 001e 00000002") + "en";
}

void ClientProxyTests::keyDown()
{
  QFETCH(int, minor);
  QFETCH(QByteArray, expected);

  ProxyUnderTest test(minor);
  test.proxy->keyDown(kKey, kMask, kButton, kLang);
  QCOMPARE(test.stream->take(), expected);
}

void ClientProxyTests::keyRepeat_data()
{
  QTest::addColumn<int>("minor");
  QTest::addColumn<QByteArray>("expected");

  QTest::newRow("1.0") << 0 << "DKRP" + QByteArray::fromHex("0061 0000 0003");
  QTest::newRow("1.1") << 1 << "DKRP" + QByteArray::fromHex("0061 0000 0003 001e");
  QTest::newRow("1.6") << 6 << "DKRP" + QByteArray::fromHex("0061 0000 0003 001e");
  QTest::newRow("1.7") << 7 << "DKRP" + QByteArray::fromHex("0061 0000 0003 001e");
  QTest::newRow("1.8") << 8 << "DKRP" + QByteArray::fromHex("0061 0000 0003 001e 00000002") + "en";
}

void ClientProxyTests::keyRepeat()
{
  QFETCH(int, minor);
  QFETCH(QByteArray, expected);

  ProxyUnderTest test(minor);
  test.proxy->keyRepeat(kKey, kMask, kCount, kButton, kLang);
  QCOMPARE(test.stream->take(), expected);
}

void ClientProxyTests::keyUp_data()
{
  QTest::addColumn<int>("minor");
  QTest::addColumn<QByteArray>("expected");

  QTest::newRow("1.0") << 0 << "DKUP" + QByteArray::fromHex("0061 0000");
  QTest::newRow("1.1") << 1 << "DKUP" + QByteArray::fromHex("0061 0000 001e");
  QTest::newRow("1.6") << 6 << "DKUP" + QByteArray::fromHex("0061 0000 001e");
  QTest::newRow("1.7") << 7 << "DKUP" + QByteArray::fromHex("0061 0000 001e");
  QTest::newRow("1.8") << 8 << "DKUP" + QByteArray::fromHex("0061 0000 001e");
}

void ClientProxyTests::keyUp()
{
  QFETCH(int, minor);
  QFETCH(QByteArray, expected);

  ProxyUnderTest test(minor);
  test.proxy->keyUp(kKey, kMask, kButton);
  QCOMPARE(test.stream->take(), expected);
}

void ClientProxyTests::layoutNegotiation()
{
  struct Peer : ClientProxy1_0 {
    using ClientProxy1_0::ClientProxy1_0;
    bool poll() { return parseMessage(reinterpret_cast<const uint8_t *>("KMLQ")); }
  };
  MockEventQueue events;
  auto *stream = new CapturingStream;
  Peer peer("client", stream, &events);
  stream->take();
  deskonnect::layout::mailbox().snapshot = QJsonObject{{"revision", "known"}, {"external", false}};
  QVERIFY(!peer.poll()); // Unadmitted connections never receive a map.
  peer.offerLayout("canonical", false);
  QVERIFY(stream->take().isEmpty()); // No proprietary frame before a negotiated poll.
  stream->incoming = QByteArray::fromHex("00000001") + "x";
  QVERIFY(peer.poll()); // Read-only peer cannot submit even with a nonempty payload.
  auto frame = stream->take();
  QVERIFY(frame.startsWith("KMLS"));
  auto map = deskonnect::layout::decode(QString::fromLatin1(frame.mid(8)));
  QCOMPARE(map.value("revision").toString(), QString("known"));
  QCOMPARE(map.value("peer").toString(), QString("canonical"));
  QVERIFY(!map.value("editable").toBool());
  peer.offerLayout("canonical", true);
  stream->incoming = QByteArray(4, 0);
  QVERIFY(peer.poll());
  const auto eligible = deskonnect::layout::decode(QString::fromLatin1(stream->take().mid(8)));
  QVERIFY(eligible.value("canRequestManager").toBool());
  QVERIFY(!eligible.value("editable").toBool());
  stream->incoming = QByteArray(4, 0);
  QVERIFY(peer.poll());
  QVERIFY(stream->take().isEmpty()); // Same revision and permission.
  const QJsonObject receipt{{"id", "request-1"}, {"accepted", true}};
  deskonnect::layout::mailbox().snapshot = QJsonObject{
      {"revision", "updated"}, {"managers", QJsonObject{{peer.layoutSession(), "canonical"}}},
      {"receipts", QJsonObject{{peer.layoutSession(), receipt}}}};
  auto readMap = [](Peer &client, CapturingStream *transport) {
    transport->incoming = QByteArray(4, 0);
    if (!client.poll()) return QJsonObject{};
    return deskonnect::layout::decode(QString::fromLatin1(transport->take().mid(8)));
  };
  const auto granted = readMap(peer, stream);
  QCOMPARE(granted.value("receipt").toObject(), receipt);
  QVERIFY(granted.value("editable").toBool());
  QVERIFY(!granted.contains("managers"));
  auto *secondStream = new CapturingStream;
  Peer second("second", secondStream, &events);
  secondStream->take();
  second.offerLayout("second", true);
  const auto secondMap = readMap(second, secondStream);
  QCOMPARE(secondMap.value("revision").toString(), QString("updated"));
  QVERIFY(!secondMap.contains("receipts"));
  QVERIFY(!secondMap.value("receipt").isObject());
  auto *reconnectedStream = new CapturingStream;
  Peer reconnected("client", reconnectedStream, &events);
  reconnectedStream->take();
  reconnected.offerLayout("canonical", true);
  const auto restored = readMap(reconnected, reconnectedStream);
  QCOMPARE(restored.value("revision").toString(), QString("updated"));
  QVERIFY(!restored.value("receipt").isObject());
  QVERIFY(!restored.value("editable").toBool());
  deskonnect::layout::mailbox().snapshot.remove("managers");
  QVERIFY(!readMap(peer, stream).value("editable").toBool());
  // A revoked peer cannot impersonate a manager by supplying a session or sender in its payload.
  const auto forged = deskonnect::layout::encode({{"action", "moveScreen"}, {"peer", "canonical"},
                                                 {"session", peer.layoutSession()}}).toLatin1();
  auto length = qToBigEndian(quint32(forged.size()));
  stream->incoming = QByteArray(reinterpret_cast<const char *>(&length), sizeof(length)) + forged;
  QVERIFY(peer.poll());
  QVERIFY(stream->take().isEmpty());
  auto &snapshot = deskonnect::layout::mailbox().snapshot;
  snapshot.insert("audioOffers", QJsonObject{{"microphone", true}});
  const QJsonObject ownTicket{{"token", "session-bound"}};
  snapshot.insert("audioTickets", QJsonObject{{peer.layoutSession(), ownTicket}});
  QVERIFY(!readMap(second, secondStream).contains("audioOffers"));
  auto identifyAudio = [&](Peer &client, CapturingStream *transport) {
    const auto message = deskonnect::layout::encode({{"action", "identify"}, {"audioVersion", 1}}).toLatin1();
    const auto size = qToBigEndian(quint32(message.size()));
    transport->incoming = QByteArray(reinterpret_cast<const char *>(&size), sizeof(size)) + message;
    if (!client.poll()) return QJsonObject{};
    return deskonnect::layout::decode(QString::fromLatin1(transport->take().mid(8)));
  };
  QCOMPARE(identifyAudio(peer, stream).value("audioTickets").toObject(), ownTicket);
  QVERIFY(identifyAudio(reconnected, reconnectedStream).value("audioTickets").toObject().isEmpty());
  second.offerLayout("second", false);
  QVERIFY(!identifyAudio(second, secondStream).contains("audioOffers"));
  stream->incoming = QByteArray::fromHex("7fffffff");
  QVERIFY(!peer.poll());
  deskonnect::layout::mailbox().snapshot = {};
}

void ClientProxyTests::sharedInputRequiresCurrentSessionGrant()
{
  static deskflow::core::ipc::CoreIpcServer ipc(nullptr);
  struct Peer : ClientProxy1_0 {
    using ClientProxy1_0::ClientProxy1_0;
    using ClientProxy1_0::parseMessage;
  };
  using namespace deskonnect::input;
  MockEventQueue events;
  auto *stream = new CapturingStream;
  Peer peer("Mini", stream, &events);
  QList<Kind> received;
  peer.sharedInput = [&](Input input) { received << input.kind; };
  auto &snapshot = deskonnect::layout::mailbox().snapshot;
  snapshot = {{"revision", "one"}};
  auto parse = [&](const char *code) { return peer.parseMessage(reinterpret_cast<const uint8_t *>(code)); };
  auto key = [&] {
    stream->incoming = QByteArray::fromHex("05 00000061 00000000 001e 0000");
    return parse("DKIN");
  };
  const QString offer = QUuid::createUuid().toString(QUuid::WithoutBraces);
  auto poll = [&](QJsonObject payload) {
    const auto text = payload.isEmpty() ? QByteArray{} : deskonnect::layout::encode(payload).toLatin1();
    auto size = qToBigEndian(quint32(text.size()));
    stream->incoming = QByteArray(reinterpret_cast<const char *>(&size), 4) + text;
    return parse("KMLQ");
  };
  peer.offerLayout("Mini", false);
  QVERIFY(!key());
  peer.offerLayout("Mini", true);
  QVERIFY(poll({{"action", "identify"}, {"inputOffer", offer}}));
  QVERIFY(key());
  QVERIFY(received.isEmpty());
  snapshot.insert("inputGrants", QJsonObject{{"another-session", offer}});
  QVERIFY(poll({}));
  QVERIFY(key());
  QVERIFY(received.isEmpty());
  snapshot.insert("inputGrants", QJsonObject{{peer.layoutSession(), offer}});
  QVERIFY(poll({}));
  QVERIFY(key());
  QCOMPARE(received, (QList<Kind>{Granted, KeyDown}));
  snapshot.remove("inputGrants");
  QVERIFY(key()); // Even an in-flight event before the next poll must be dropped.
  QCOMPARE(received.size(), 2);
  QVERIFY(poll({}));
  QCOMPARE(received.last(), Release);
  snapshot = {};
}

QTEST_MAIN(ClientProxyTests)
