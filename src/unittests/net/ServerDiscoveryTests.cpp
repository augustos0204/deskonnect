// SPDX-FileCopyrightText: (C) 2026 Deskflow Developers
// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception

#include "common/Settings.h"
#include <QDir>
#include "net/LegacyDiscovery.h"
#include "net/SecureUtils.h"
#include "net/ServerDiscovery.h"

#include <QFile>
#include <QSslKey>
#include <QSslServer>
#include <QTemporaryDir>

#include <QJsonDocument>
#include <QTest>
#include <QUdpSocket>

namespace {
QJsonObject announcement()
{
  return {{"service", "deskflow"}, {"schemaVersion", 1}, {"name", "Studio"}, {"port", 25001},
          {"protocol", "synergy"}, {"os", "macos"},      {"tls", true}};
}
QJsonObject parse(const QJsonObject &object)
{
  return deskflow::discovery::parseAnnouncement(QJsonDocument(object).toJson(), QHostAddress("192.0.2.5"));
}
} // namespace

class ServerDiscoveryTests : public QObject
{
  Q_OBJECT
private Q_SLOTS:
  void discoversUnsavedPeer_data()
  {
    QTest::addColumn<bool>("tls");
    QTest::addColumn<bool>("compatible");
    QTest::addColumn<bool>("mutual");
    QTest::newRow("cleartext") << false << true << false;
    QTest::newRow("self-signed TLS") << true << true << false;
    QTest::newRow("mutual TLS with pinned server") << true << true << true;
    QTest::newRow("unrelated service") << false << false << false;
  }

  void discoversUnsavedPeer()
  {
    QFETCH(bool, tls);
    QFETCH(bool, compatible);
    QFETCH(bool, mutual);
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    Settings::setSettingsFile(profile.filePath("deskflow.ini"));
    Settings::setValue(Settings::Security::TlsEnabled, tls);

    QTcpServer plain;
    QSslServer secure;
    QTcpServer &peer = tls ? static_cast<QTcpServer &>(secure) : plain;
    if (tls) {
      const auto path = profile.filePath("server.pem");
      deskflow::generatePemSelfSignedCert(path);
      QFile file(path);
      QVERIFY(file.open(QIODevice::ReadOnly));
      const auto pem = file.readAll();
      auto config = secure.sslConfiguration();
      config.setLocalCertificate(QSslCertificate(pem));
      config.setPrivateKey(QSslKey(pem, QSsl::Rsa));
      config.setPeerVerifyMode(QSslSocket::VerifyNone);
      if (mutual) {
        config.addCaCertificate(QSslCertificate(pem));
        config.setPeerVerifyMode(QSslSocket::VerifyPeer);
        Settings::setValue(Settings::Security::Certificate, path);
        QVERIFY(QDir().mkpath(Settings::tlsDir()));
        QFile store(Settings::tlsTrustedServersDb());
        QVERIFY(store.open(QIODevice::WriteOnly));
        store.write("v2:sha256:" + QSslCertificate(pem).digest(QCryptographicHash::Sha256).toHex() + "\n");
      }
      secure.setSslConfiguration(config);
    }
    QVERIFY2(peer.listen(QHostAddress::LocalHost), qPrintable(peer.errorString()));
    int connections = 0;
    connect(&peer, &QTcpServer::pendingConnectionAvailable, this, [&] {
      ++connections;
      auto *socket = peer.nextPendingConnection();
      QByteArray greeting = QByteArray::fromHex("0000000b") + (compatible ? "Barrier" : "Unknown") +
                            QByteArray::fromHex("00010008");
      socket->write(greeting.first(5));
      QTimer::singleShot(10, socket, [socket, greeting] { socket->write(greeting.sliced(5)); });
    });
    QNetworkAddressEntry network;
    network.setIp(QHostAddress("127.0.0.2"));
    network.setPrefixLength(30);
    QJsonObject result;
    deskflow::discovery::appendLocalServers(result, {network, network}, peer.serverPort());
    QCOMPARE(connections, 1);
    const auto rows = result.value("servers").toArray();
    QCOMPARE(rows.size(), compatible ? 1 : 0);
    if (compatible) {
      const auto row = rows.first().toObject();
      QCOMPARE(row.value("host").toString(), QString("127.0.0.1"));
      QCOMPARE(row.value("protocol").toString(), QString("barrier"));
      QCOMPARE(row.value("tls").toBool(), tls);
      deskflow::discovery::appendLocalServers(result, {network}, peer.serverPort());
      QCOMPARE(connections, 1);
      QCOMPARE(result.value("servers").toArray(), rows);
    }
  }

  void identifiesSender()
  {
    auto packet = announcement();
    packet.insert("host", "192.0.2.99");
    auto expected = announcement();
    expected.remove("service");
    expected.remove("schemaVersion");
    expected.insert("host", "192.0.2.5");
    QCOMPARE(parse(packet), expected);
  }

  void preservesOnlyRecognizedProduct()
  {
    auto packet = announcement();
    for (const auto &product : {QString("deskflow"), QString("deskonnect")}) {
      packet.insert("product", product);
      QCOMPARE(parse(packet).value("product").toString(), product);
    }
    packet.insert("product", "other");
    QVERIFY(!parse(packet).isEmpty());
    QVERIFY(!parse(packet).contains("product"));
  }

  void rejectsInvalid_data()
  {
    QTest::addColumn<QString>("field");
    QTest::addColumn<QJsonValue>("value");
    QTest::newRow("other service") << QString("service") << QJsonValue("another-service");
    QTest::newRow("new schema") << QString("schemaVersion") << QJsonValue(2);
    QTest::newRow("fractional port") << QString("port") << QJsonValue(3.5);
    QTest::newRow("port zero") << QString("port") << QJsonValue(0);
    QTest::newRow("large port") << QString("port") << QJsonValue(65536);
    QTest::newRow("invalid family") << QString("protocol") << QJsonValue("http");
    QTest::newRow("missing os") << QString("os") << QJsonValue(QJsonValue::Undefined);
    QTest::newRow("tls string") << QString("tls") << QJsonValue("false");
    QTest::newRow("empty name") << QString("name") << QJsonValue(" ");
    QTest::newRow("control in name") << QString("name") << QJsonValue("a\nb");
  }

  void rejectsInvalid()
  {
    QFETCH(QString, field);
    QFETCH(QJsonValue, value);
    auto packet = announcement();
    packet.insert(field, value);
    QVERIFY(parse(packet).isEmpty());
  }

  void rejectsInvalidEnvelope()
  {
    using deskflow::discovery::parseAnnouncement;
    const auto valid = QJsonDocument(announcement()).toJson();
    QVERIFY(parseAnnouncement(valid, QHostAddress::AnyIPv4).isEmpty());
    QVERIFY(parseAnnouncement(valid, QHostAddress("239.255.24.80")).isEmpty());
    QVERIFY(parseAnnouncement(valid + QByteArray(1201, ' '), QHostAddress::LocalHost).isEmpty());
    QVERIFY(parseAnnouncement("{", QHostAddress::LocalHost).isEmpty());
  }

  void collectsFreshSnapshotOverUdp()
  {
    QUdpSocket receiver, sender;
    QVERIFY2(receiver.bind(QHostAddress::LocalHost, 0), qPrintable(receiver.errorString()));
    const auto send = [&](const QByteArray &bytes) {
      QCOMPARE(sender.writeDatagram(bytes, QHostAddress::LocalHost, receiver.localPort()), bytes.size());
    };
    auto record = announcement();
    send(QJsonDocument(record).toJson());
    record.insert("name", "Studio renamed");
    send(QJsonDocument(record).toJson());
    send("another service");
    const auto rows = deskflow::discovery::collectAnnouncements({&receiver}, 100);
    QCOMPARE(rows.size(), 1);
    QCOMPARE(rows.first().toObject().value("host").toString(), QString("127.0.0.1"));
    QCOMPARE(rows.first().toObject().value("name").toString(), QString("Studio renamed"));
    QVERIFY(deskflow::discovery::collectAnnouncements({&receiver}, 50).isEmpty());
  }
};

QTEST_GUILESS_MAIN(ServerDiscoveryTests)
#include "ServerDiscoveryTests.moc"
