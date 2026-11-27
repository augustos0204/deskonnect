// SPDX-FileCopyrightText: (C) 2026 Deskflow Developers
// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception

#include "net/LegacyDiscovery.h"

#include "common/NetworkProtocol.h"
#include "common/Settings.h"
#include "deskflow/ProtocolTypes.h"
#include "net/FingerprintDatabase.h"
#include "net/NetworkAddress.h"
#include "net/SocketException.h"

#include <QEventLoop>
#include <QNetworkProxy>
#include <QFile>
#include <QJsonArray>
#include <QSet>
#include <QSslConfiguration>
#include <QSslError>
#include <QSslKey>
#include <QSslSocket>
#include <QTimer>
#include <QtEndian>

namespace deskflow::discovery {
namespace {

constexpr int maxSavedEndpoints = 32;
constexpr int helloSize = 4 + 7 + 2 + 2;

bool trusted(const QSslSocket &socket, const FingerprintDatabase &database)
{
  const auto certificate = socket.peerCertificate();
  return !certificate.isNull() &&
         database.isTrusted({QCryptographicHash::Sha256, certificate.digest(QCryptographicHash::Sha256)});
}

QString protocolFromHello(const QByteArray &hello)
{
  if (hello.size() != helloSize || qFromBigEndian<quint32>(hello.constData()) != helloSize - 4)
    return {};
  const auto major = qFromBigEndian<qint16>(hello.constData() + 11);
  const auto minor = qFromBigEndian<qint16>(hello.constData() + 13);
  if (major != kProtocolMajorVersion || minor < 6)
    return {};
  return networkProtocolToOption(networkProtocolFromString(QString::fromLatin1(hello.sliced(4, 7))));
}

using Endpoint = QPair<QString, int>;

void probe(QJsonObject &result, const QList<Endpoint> &candidates, bool local)
{
  if (candidates.isEmpty())
    return;
  auto servers = result.value("servers").toArray();
  QSet<Endpoint> reported;
  for (const auto &item : std::as_const(servers)) {
    const auto row = item.toObject();
    reported.insert({row.value("host").toString(), row.value("port").toInt()});
  }
  const bool tls = Settings::value(Settings::Security::TlsEnabled).toBool();
  FingerprintDatabase database;
  QSslConfiguration config = QSslConfiguration::defaultConfiguration();
  if (tls) {
    database.read(Settings::tlsTrustedServersDb());
    if (!local && database.fingerprints().isEmpty())
      return;
    config.setProtocol(QSsl::TlsV1_2OrLater);
    QFile pem(Settings::value(Settings::Security::Certificate).toString());
    if (pem.open(QIODevice::ReadOnly)) {
      const auto bytes = pem.readAll();
      config.setLocalCertificate(QSslCertificate(bytes));
      config.setPrivateKey(QSslKey(bytes, QSsl::Rsa));
    }
  }

  QSslConfiguration anonymous;
  anonymous.setProtocol(QSsl::TlsV1_2OrLater);
  anonymous.setPeerVerifyMode(QSslSocket::QueryPeer);
  QList<Endpoint> pinned;
  constexpr int batchSize = 48;
  for (qsizetype first = 0; first < candidates.size(); first += batchSize) {
    int pending = 0;
    QEventLoop loop;
    for (const auto &[host, port] : candidates.sliced(first, qMin<qsizetype>(batchSize, candidates.size() - first))) {
      if (reported.contains({host, port}))
        continue;
      auto *socket = new QSslSocket(&loop);
      socket->setProxy(QNetworkProxy::NoProxy);
      socket->setReadBufferSize(helloSize);
      ++pending;
      QObject::connect(socket, &QAbstractSocket::stateChanged, &loop, [&](QAbstractSocket::SocketState state) {
        if (state == QAbstractSocket::UnconnectedState && --pending == 0)
          loop.quit();
      });
      QObject::connect(socket, &QSslSocket::readyRead, &loop, [&, socket, host, port] {
        if (socket->bytesAvailable() < helloSize)
          return;
        const auto protocol = protocolFromHello(socket->read(helloSize));
        const auto address = socket->peerAddress().toString();
        if (!protocol.isEmpty() && (!tls || (socket->isEncrypted() && (local || trusted(*socket, database)))) &&
            !reported.contains({address, port})) {
          reported.insert({address, port});
          servers.append(QJsonObject{
              {"host", address}, {"port", port}, {"name", host}, {"protocol", protocol}, {"os", "unknown"}, {"tls", tls}
          });
        }
        socket->abort();
      });
      if (tls) {
        socket->setSslConfiguration(local ? anonymous : config);
        if (local) {
          // A server requiring a client certificate can be retried with the profile identity only if pinned.
          const auto rememberPinned = [&, socket, host, port] {
            if (trusted(*socket, database) && !pinned.contains({host, port}))
              pinned.append({host, port});
          };
          QObject::connect(socket, &QSslSocket::peerVerifyError, &loop, rememberPinned);
          QObject::connect(socket, &QSslSocket::encrypted, &loop, rememberPinned);
          QObject::connect(socket, &QSslSocket::errorOccurred, &loop, rememberPinned);
        } else {
          QObject::connect(socket, &QSslSocket::sslErrors, &loop, [&, socket](const QList<QSslError> &errors) {
            if (trusted(*socket, database))
              socket->ignoreSslErrors(errors);
          });
        }
        socket->connectToHostEncrypted(host, port);
      } else {
        socket->connectToHost(host, port);
      }
    }
    if (pending) {
      QTimer::singleShot(1800, &loop, &QEventLoop::quit);
      loop.exec();
    }
  }
  result.insert("servers", servers);
  if (!pinned.isEmpty())
    probe(result, pinned, false);
}

} // namespace

QList<QNetworkAddressEntry> localDiscoveryNetworks()
{
  QList<QNetworkAddressEntry> networks;
  for (const auto &iface : QNetworkInterface::allInterfaces()) {
    const auto flags = iface.flags();
    if (!flags.testFlag(QNetworkInterface::IsUp) || !flags.testFlag(QNetworkInterface::IsRunning) ||
        !flags.testFlag(QNetworkInterface::CanBroadcast) || flags.testFlag(QNetworkInterface::IsLoopBack) ||
        flags.testFlag(QNetworkInterface::IsPointToPoint))
      continue;
    networks.append(iface.addressEntries());
  }
  return networks;
}

void appendLocalServers(QJsonObject &result, const QList<QNetworkAddressEntry> &networks, quint16 port)
{
  QSet<quint32> own, seen;
  for (const auto &entry : networks)
    own.insert(entry.ip().toIPv4Address());
  QList<Endpoint> candidates;
  for (const auto &entry : networks) {
    if (entry.ip().protocol() != QAbstractSocket::IPv4Protocol || entry.prefixLength() <= 0 || entry.prefixLength() >= 32)
      continue;
    const auto ip = entry.ip().toIPv4Address();
    const auto mask = entry.netmask().toIPv4Address();
    const auto start = qMax(ip & 0xffffff00U, ip & mask);
    const auto end = qMin(start | 255U, ip | ~mask);
    for (quint64 address = start; address <= end; ++address) {
      if (own.contains(address) || seen.contains(address) ||
          (entry.prefixLength() < 31 && (address == (ip & mask) || address == (ip | ~mask))))
        continue;
      seen.insert(address);
      candidates.append({QHostAddress(quint32(address)).toString(), port});
    }
  }
  probe(result, candidates, true);
}

void appendConfiguredServers(QJsonObject &result)
{
  const int port = Settings::value(Settings::Core::Port).toInt();
  auto hosts = Settings::value(Settings::Client::RemoteHost).toString().split(',', Qt::SkipEmptyParts);
  hosts.append(Settings::value(Settings::Client::RecentRemoteHosts).toStringList());
  QList<Endpoint> candidates;
  for (const auto &host : std::as_const(hosts)) {
    try {
      const NetworkAddress endpoint(host.trimmed().toStdString(), port);
      const Endpoint candidate{QString::fromStdString(endpoint.getHostname()), endpoint.getPort()};
      if (!candidate.first.isEmpty() && !candidates.contains(candidate))
        candidates.append(candidate);
      if (candidates.size() == maxSavedEndpoints)
        break;
    } catch (const SocketAddressException &) {
      continue;
    }
  }
  probe(result, candidates, false);
}

} // namespace deskflow::discovery
