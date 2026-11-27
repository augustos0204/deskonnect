/*
 * SPDX-FileCopyrightText: (C) 2026 Deskflow Developers
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "net/ServerDiscovery.h"

#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMap>
#include <QNetworkDatagram>
#include <QNetworkInterface>
#include <QUdpSocket>

#include <algorithm>
#include <utility>

namespace deskflow::discovery {
namespace {

constexpr quint16 discoveryPort = 24801;
constexpr int maxPayload = 1200;
constexpr int maxEndpoints = 256;
const QHostAddress groupV4(QStringLiteral("239.255.24.80"));
const QHostAddress groupV6(QStringLiteral("ff12::60e0"));

QString operatingSystem()
{
#if defined(Q_OS_WIN)
  return QStringLiteral("windows");
#elif defined(Q_OS_MACOS)
  return QStringLiteral("macos");
#elif defined(Q_OS_LINUX)
  return QStringLiteral("linux");
#elif defined(Q_OS_FREEBSD)
  return QStringLiteral("freebsd");
#else
  return QStringLiteral("unknown");
#endif
}

bool multicastCapable(const QNetworkInterface &iface)
{
  const auto flags = iface.flags();
  return flags.testFlag(QNetworkInterface::IsUp) && flags.testFlag(QNetworkInterface::IsRunning) &&
         flags.testFlag(QNetworkInterface::CanMulticast) && !flags.testFlag(QNetworkInterface::IsLoopBack);
}

void advertise(const QHostAddress &boundAddress, const QByteArray &payload)
{
  const bool ipv4 = boundAddress.protocol() == QAbstractSocket::IPv4Protocol;
  const bool wildcard = boundAddress == (ipv4 ? QHostAddress::AnyIPv4 : QHostAddress::AnyIPv6);
  for (const auto &iface : QNetworkInterface::allInterfaces()) {
    const auto scope = boundAddress.scopeId();
    if (!multicastCapable(iface) ||
        (!scope.isEmpty() && scope != iface.name() && scope != QString::number(iface.index())))
      continue;
    for (const auto &entry : iface.addressEntries()) {
      const auto address = entry.ip();
      if (address.protocol() != boundAddress.protocol() || (!wildcard && !address.isEqual(boundAddress)))
        continue;
      QUdpSocket socket;
      if (!socket.bind(address, 0))
        continue;
      socket.setMulticastInterface(iface);
      socket.setSocketOption(QAbstractSocket::MulticastTtlOption, 1);
      QNetworkDatagram packet(payload, ipv4 ? groupV4 : groupV6, discoveryPort);
      packet.setInterfaceIndex(iface.index());
      socket.writeDatagram(packet);
    }
  }
}

bool listen(QUdpSocket &socket, const QHostAddress &group)
{
  const auto wildcard =
      group.protocol() == QAbstractSocket::IPv4Protocol ? QHostAddress::AnyIPv4 : QHostAddress::AnyIPv6;
  if (!socket.bind(wildcard, discoveryPort, QUdpSocket::ShareAddress | QUdpSocket::ReuseAddressHint))
    return false;
  bool joined = false;
  for (const auto &iface : QNetworkInterface::allInterfaces()) {
    if (multicastCapable(iface) && socket.joinMulticastGroup(group, iface))
      joined = true;
  }
  return joined;
}

} // namespace

QJsonObject parseAnnouncement(const QByteArray &payload, const QHostAddress &sender)
{
  if (payload.size() > maxPayload || sender.isNull() || sender.isMulticast() || sender == QHostAddress::AnyIPv4 ||
      sender == QHostAddress::AnyIPv6 || sender == QHostAddress::Broadcast)
    return {};
  const auto object = QJsonDocument::fromJson(payload).object();
  const auto name = object.value("name").toString();
  const auto port = object.value("port").toInt();
  const auto protocol = object.value("protocol").toString();
  const auto os = object.value("os").toString();
  if (object.value("service").toString() != QStringLiteral("deskflow") || object.value("schemaVersion").toInt() != 1 ||
      name.trimmed().isEmpty() || name.size() > 255 || port < 1 || port > 65535 || !object.value("tls").isBool() ||
      (protocol != QStringLiteral("barrier") && protocol != QStringLiteral("synergy")))
    return {};
  static const QStringList supportedOS = {"windows", "macos", "linux", "freebsd", "unknown"};
  if (!supportedOS.contains(os))
    return {};
  for (const auto character : name) {
    if (!character.isPrint())
      return {};
  }
  QJsonObject result = {{"name", name},         {"port", port}, {"host", sender.toString()},
          {"protocol", protocol}, {"os", os},     {"tls", object.value("tls")}};
  const auto product = object.value("product").toString();
  if (product == "deskflow" || product == "deskonnect")
    result.insert("product", product);
  return result;
}

QJsonArray collectAnnouncements(const QList<QUdpSocket *> &sockets, int timeoutMs)
{
  QMap<QString, QJsonObject> endpoints;
  auto receive = [&endpoints](QUdpSocket &socket) {
    // Yield between batches to service the deadline even on a busy link.
    for (int i = 0; i < 64 && socket.hasPendingDatagrams(); ++i) {
      const auto packet = socket.receiveDatagram(maxPayload + 1);
      auto sender = packet.senderAddress();
      if (sender.protocol() == QAbstractSocket::IPv6Protocol && sender.isLinkLocal() && sender.scopeId().isEmpty()) {
        if (!packet.interfaceIndex())
          continue;
        sender.setScopeId(QString::number(packet.interfaceIndex()));
      }
      const auto endpoint = parseAnnouncement(packet.data(), sender);
      if (endpoint.isEmpty())
        continue;
      const QString key = sender.toString() + '/' + QString::number(endpoint.value("port").toInt());
      if (endpoints.size() < maxEndpoints || endpoints.contains(key))
        endpoints.insert(key, endpoint);
    }
  };
  QEventLoop loop;
  auto drain = [&] {
    for (auto *socket : sockets)
      receive(*socket);
  };
  // The timer also drains any backlog exceeding the per-socket batch limit.
  QTimer poll;
  QObject::connect(&poll, &QTimer::timeout, &loop, drain);
  poll.start(25);
  QTimer::singleShot(std::max(timeoutMs, 0), &loop, &QEventLoop::quit);
  loop.exec();
  drain();
  QJsonArray servers;
  for (const auto &endpoint : std::as_const(endpoints))
    servers.append(endpoint);
  return servers;
}

QJsonObject discover(int timeoutMs)
{
  QUdpSocket ipv4, ipv6;
  QList<QUdpSocket *> sockets;
  if (listen(ipv4, groupV4))
    sockets << &ipv4;
  if (listen(ipv6, groupV6))
    sockets << &ipv6;
  if (sockets.isEmpty()) {
    qWarning("unable to listen for Deskflow multicast announcements on any interface");
    return {{"schemaVersion", 1}, {"servers", QJsonArray{}}, {"multicastUnavailable", true}};
  }
  return {{"schemaVersion", 1}, {"servers", collectAnnouncements(sockets, timeoutMs)}};
}

void ServerAdvertisement::start(
    const QHostAddress &boundAddress, const QString &name, int port, const QString &protocol, bool tls
)
{
  const QJsonObject record = {{"service", "deskflow"}, {"schemaVersion", 1},      {"name", name}, {"port", port},
                              {"protocol", protocol},  {"os", operatingSystem()}, {"tls", tls}, {"product", "deskonnect"}};
  const auto payload = QJsonDocument(record).toJson(QJsonDocument::Compact);
  QMetaObject::invokeMethod(
      &m_timer,
      [this, boundAddress, payload] {
        m_timer.stop();
        m_timer.disconnect();
        auto send = [boundAddress, payload] { advertise(boundAddress, payload); };
        QObject::connect(&m_timer, &QTimer::timeout, &m_timer, send);
        m_timer.start(750);
        send();
      },
      Qt::QueuedConnection
  );
}

void ServerAdvertisement::stop()
{
  QMetaObject::invokeMethod(&m_timer, &QTimer::stop, Qt::QueuedConnection);
}

} // namespace deskflow::discovery
