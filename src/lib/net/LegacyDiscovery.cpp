// SPDX-FileCopyrightText: (C) 2026 Deskflow Developers
// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception

#include "net/LegacyDiscovery.h"

#include "common/NetworkProtocol.h"
#include "common/Settings.h"
#include "deskflow/ProtocolTypes.h"
#include "net/FingerprintDatabase.h"
#include "net/NetworkAddress.h"
#include "net/SocketException.h"
#include "net/SecureUtils.h"

#include <openssl/err.h>
#include <openssl/ssl.h>

#include <memory>

#include <QEventLoop>
#include <QNetworkProxy>
#include <QFile>
#include <QJsonArray>
#include <QSet>
#include <QTcpSocket>
#include <QUrl>
#include <QTimer>
#include <QtEndian>

namespace deskflow::discovery {
namespace {

constexpr int maxSavedEndpoints = 32;
constexpr int helloSize = 4 + 7 + 2 + 2;

// Deskflow profiles trust the SHA-256 fingerprint of the leaf certificate.
bool trusted(X509 *certificate, const FingerprintDatabase &database)
{
  unsigned char digest[EVP_MAX_MD_SIZE];
  unsigned int length = 0;
  return certificate && X509_digest(certificate, EVP_sha256(), digest, &length) == 1 &&
         database.isTrusted({QCryptographicHash::Sha256, QByteArray(reinterpret_cast<const char *>(digest), length)});
}

struct ProbePolicy
{
  const FingerprintDatabase &pins;
  bool local;
  SSL_CTX *identity;
};

int verifyServer(X509_STORE_CTX *chain, void *arg)
{
  const auto &policy = *static_cast<ProbePolicy *>(arg);
  // Local discovery can read the public greeting anonymously. Saved peers must match a pin.
  return policy.local || trusted(X509_STORE_CTX_get0_cert(chain), policy.pins);
}

int selectClientIdentity(SSL *ssl, X509 **certificate, EVP_PKEY **key)
{
  const auto &policy = *static_cast<ProbePolicy *>(SSL_get_app_data(ssl));
  if (!policy.identity || !trusted(SSL_get0_peer_certificate(ssl), policy.pins))
    return 0;
  *certificate = SSL_CTX_get0_certificate(policy.identity);
  *key = SSL_CTX_get0_privatekey(policy.identity);
  X509_up_ref(*certificate);
  EVP_PKEY_up_ref(*key);
  return 1;
}

// Pump OpenSSL through the existing asynchronous TCP socket. The same handshake
// observes the server certificate and selects the identity, including on macOS.
template<class OnHello>
bool readTlsHello(QTcpSocket *socket, SSL_CTX *context, ProbePolicy &policy, const QString &host, OnHello onHello)
{
  auto ssl = std::shared_ptr<SSL>(SSL_new(context), SSL_free);
  if (!ssl)
    return false;
  if (QHostAddress(host).isNull() && !SSL_set_tlsext_host_name(ssl.get(), QUrl::toAce(host).constData()))
    return false;
  BIO *input = BIO_new(BIO_s_mem());
  BIO *output = BIO_new(BIO_s_mem());
  if (!input || !output) {
    BIO_free(input);
    BIO_free(output);
    return false;
  }
  SSL_set_bio(ssl.get(), input, output);
  SSL_set_connect_state(ssl.get());
  SSL_set_app_data(ssl.get(), &policy);
  auto pump = [socket, ssl, input, output, onHello, hello = QByteArray()]() mutable {
    const auto data = socket->readAll();
    if (!data.isEmpty() && BIO_write(input, data.constData(), int(data.size())) != data.size()) {
      socket->abort();
      return;
    }
    while (hello.size() < helloSize) {
      char bytes[helloSize];
      ERR_clear_error();
      const int received = SSL_read(ssl.get(), bytes, int(helloSize - hello.size()));
      const int error = received > 0 ? SSL_ERROR_NONE : SSL_get_error(ssl.get(), received);
      char outgoing[4096];
      int size;
      while ((size = BIO_read(output, outgoing, sizeof(outgoing))) > 0)
        socket->write(outgoing, size);
      if (received <= 0) {
        if (error != SSL_ERROR_WANT_READ)
          socket->abort();
        return;
      }
      hello.append(bytes, received);
    }
    onHello(hello, SSL_get0_peer_certificate(ssl.get()));
  };
  // readyRead owns the partial greeting; connected only produces the ClientHello.
  QObject::connect(socket, &QTcpSocket::connected, socket, pump);
  QObject::connect(socket, &QTcpSocket::readyRead, socket, pump);
  return true;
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
  using Context = std::unique_ptr<SSL_CTX, decltype(&SSL_CTX_free)>;
  Context context(nullptr, SSL_CTX_free), identity(nullptr, SSL_CTX_free);
  ProbePolicy policy{database, local, nullptr};
  if (tls) {
    database.read(Settings::tlsTrustedServersDb());
    if (!local && database.fingerprints().isEmpty())
      return;
    context.reset(SSL_CTX_new(TLS_client_method()));
    if (!context || !SSL_CTX_set_min_proto_version(context.get(), TLS1_2_VERSION))
      return;
    if (!database.fingerprints().isEmpty()) {
      const auto pem = QFile::encodeName(Settings::value(Settings::Security::Certificate).toString());
      identity.reset(SSL_CTX_new(TLS_client_method()));
      if (identity)
        SSL_CTX_set_default_passwd_cb(identity.get(), [](char *, int, int, void *) { return 0; });
      if (identity && SSL_CTX_use_certificate_file(identity.get(), pem.constData(), SSL_FILETYPE_PEM) == 1 &&
          SSL_CTX_use_PrivateKey_file(identity.get(), pem.constData(), SSL_FILETYPE_PEM) == 1 &&
          SSL_CTX_check_private_key(identity.get()) == 1)
        policy.identity = identity.get();
    }
    SSL_CTX_set_verify(context.get(), SSL_VERIFY_PEER, nullptr);
    SSL_CTX_set_cert_verify_callback(context.get(), verifyServer, &policy);
    SSL_CTX_set_client_cert_cb(context.get(), selectClientIdentity);
  }

  constexpr int batchSize = 48;
  for (qsizetype first = 0; first < candidates.size(); first += batchSize) {
    int pending = 0;
    QEventLoop loop;
    for (const auto &[host, port] : candidates.sliced(first, qMin<qsizetype>(batchSize, candidates.size() - first))) {
      if (reported.contains({host, port}))
        continue;
      auto *socket = new QTcpSocket(&loop);
      socket->setProxy(QNetworkProxy::NoProxy);
      socket->setReadBufferSize(tls ? 16384 : helloSize);
      QObject::connect(socket, &QAbstractSocket::stateChanged, &loop, [&](QAbstractSocket::SocketState state) {
        if (state == QAbstractSocket::UnconnectedState && --pending == 0)
          loop.quit();
      });
      auto onHello = [&, socket, host, port](const QByteArray &hello, X509 *certificate) {
        const auto protocol = protocolFromHello(hello);
        const auto address = socket->peerAddress().toString();
        if (!protocol.isEmpty() && !reported.contains({address, port})) {
          reported.insert({address, port});
          QJsonObject row{
              {"host", address}, {"port", port}, {"name", host}, {"protocol", protocol}, {"os", "unknown"}, {"tls", tls}
          };
          if (certificate && trusted(certificate, database)) {
            const auto product = certificateProductHint(certificate);
            if (!product.isEmpty()) row.insert("product", product);
          }
          servers.append(row);
        }
        socket->abort();
      };
      if (tls) {
        if (!readTlsHello(socket, context.get(), policy, host, onHello))
          continue;
      } else {
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket, onHello] {
          if (socket->bytesAvailable() >= helloSize)
            onHello(socket->read(helloSize), nullptr);
        });
      }
      ++pending;
      socket->connectToHost(host, port);
    }
    if (pending) {
      QTimer::singleShot(1800, &loop, &QEventLoop::quit);
      loop.exec();
    }
  }
  result.insert("servers", servers);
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
