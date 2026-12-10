// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "AudioSession.h"
#include <QCoreApplication>
#include <QFileInfo>
#include <QJsonDocument>
#include <QStandardPaths>
#include <QUuid>
#include <QVersionNumber>

namespace {
bool validKind(const QString &kind) { return kind == "speaker" || kind == "microphone"; }
}
AudioSession::AudioSession(QObject *parent) : QObject(parent)
{
  m_speakerGrace.setSingleShot(true);
  connect(&m_speakerGrace, &QTimer::timeout, this, [this] {
    discardParkedSpeaker();
    if (changed) changed();
  });
  m_program = QCoreApplication::applicationDirPath() + "/deskonnect-audio-endpoint";
#ifdef Q_OS_WIN
  m_program += ".exe";
#endif
  connect(&m_discovery, &QProcess::finished, this, [this](int code) {
    const auto doc = QJsonDocument::fromJson(m_discovery.readAllStandardOutput());
#ifndef Q_OS_LINUX
    m_virtual = !code && doc.object().value("virtual").toBool();
#ifdef Q_OS_MACOS
    m_halUpdate = {};
    const auto installed = QVersionNumber::fromString(doc.object().value("installedHal").toString());
    const auto bundled = QVersionNumber::fromString(doc.object().value("bundledHal").toString());
    if (!code && !installed.isNull() && installed.normalized() < bundled.normalized())
      m_halUpdate = {{"from", installed.toString()}, {"to", bundled.toString()}};
#endif
    m_devices = doc.object().value("devices").toArray();
#else
    auto graph = doc.array();
    m_devices = {};
    if (!code) for (const auto &item : graph) {
      const auto obj = item.toObject();
      if (obj.value("type") != "PipeWire:Interface:Node") continue;
      const auto p = obj.value("info").toObject().value("props").toObject();
      const auto cls = p.value("media.class").toString();
      if (cls != "Audio/Source" && cls != "Audio/Sink") continue;
      if (p.value("node.virtual").toBool() || p.value("node.name").toString().startsWith("deskonnect.")) continue;
      const auto serial = p.value("object.serial").toInteger();
      if (serial <= 0) continue;
      m_devices.append(QJsonObject{{"id", QString::number(serial)}, {"name", p.value("node.description").toString(p.value("node.name").toString())},
                                   {"kind", cls == "Audio/Sink" ? "speaker" : "microphone"}});
    }
#endif
    if (changed) changed();
  });
}
AudioSession::~AudioSession()
{
  m_discovery.disconnect(this);
  changed = {};
  error = {};
  reset();
}
bool AudioSession::supported() const
{
#ifndef Q_OS_LINUX
  return QFileInfo(m_program).isExecutable();
#else
  return QFileInfo(m_program).isExecutable() && !QStandardPaths::findExecutable("pw-cat").isEmpty()
         && !QStandardPaths::findExecutable("pw-dump").isEmpty();
#endif
}
void AudioSession::discover()
{
  if (!supported() || m_discovery.state() != QProcess::NotRunning) return;
#ifdef Q_OS_LINUX
  m_discovery.start("pw-dump", {});
#else
  m_discovery.start(m_program, {"list"});
#endif
}
QJsonObject AudioSession::offers() const
{
  // A client can request the server's default output. Only approve() opens it.
  QJsonObject result{{"speaker", true}};
  for (const auto &kind : m_selected.keys()) if (m_selected.value(kind) != "remote") result.insert(kind, true);
  return result;
}
QJsonObject AudioSession::peerSources() const
{
  QJsonObject sources;
  for (const auto &session : m_peers.keys()) {
    const auto peer = m_peers.value(session).toObject();
    const auto requests = peer.value("requests").toObject();
    QJsonObject kinds;
    for (const auto &kind : requests.keys()) {
      const auto offer = requests.value(kind).toObject();
      if (offer.value("offer").toBool()) kinds.insert(kind, offer.value("id"));
    }
    if (!kinds.isEmpty()) sources.insert(session, QJsonObject{{"peer", peer.value("peer")}, {"offers", kinds}});
  }
  return sources;
}
void AudioSession::parkSpeaker()
{
  if (m_parkedSpeaker || m_speakerEpoch.isEmpty()) return;
  auto *link = m_links.value("speaker");
  if (!link || !(m_parkedSpeaker = link->takeVirtualSpeaker())) return;
  m_parkedSpeaker->setParent(this);
  connect(m_parkedSpeaker, &QProcess::readyReadStandardOutput, this, [this] {
    m_parkedSpeaker->readAllStandardOutput();
  });
  m_speakerGrace.start(2500);
}
QProcess *AudioSession::releaseParkedSpeaker()
{
  auto *worker = m_parkedSpeaker;
  if (worker) worker->disconnect(this);
  m_speakerGrace.stop();
  m_parkedSpeaker = nullptr;
  return worker;
}
void AudioSession::discardParkedSpeaker()
{
  auto *worker = releaseParkedSpeaker();
  if (!worker) return;
  worker->terminate();
  if (!worker->waitForFinished(200)) worker->kill();
  delete worker;
}
QJsonObject AudioSession::state() const
{
  QJsonArray routes;
  QJsonObject localActive;
  for (const auto &key : m_sessions.keys()) {
    const auto kind = key.section('/', 0, 0);
    const bool active = m_active.value(key).toBool();
    if (active && (key == kind || m_links.value(key)->usesLocalDevice())) localActive.insert(kind, true);
    if (key != kind) routes.append(QJsonObject{{"kind", kind}, {"session", m_sessions.value(key)}, {"source", m_sources.value(key)},
                                             {"usesLocalVirtual", key == kind + "/local"}, {"active", active},
                                             {"reconnecting", !active && m_approvals.value(key).retry != nullptr}});
  }
#ifdef Q_OS_MACOS
  const bool macSetup = QFileInfo::exists(QCoreApplication::applicationDirPath() + "/../Resources/Audio/DeskonnectAudio.pkg");
#else
  constexpr bool macSetup = false;
#endif
  return {{"halUpdate", m_halUpdate}, {"macSetup", macSetup}, {"supported", supported()}, {"virtual", m_virtual}, {"devices", m_devices}, {"selected", m_selected},
          {"speakerRecovering", m_parkedSpeaker != nullptr}, {"peers", m_peers}, {"routes", routes}, {"active", localActive}};
}
QString AudioSession::routeFor(const QString &session, const QString &kind) const
{
  for (const auto &key : m_sessions.keys())
    if (key.section('/', 0, 0) == kind && (m_sessions.value(key) == session || m_sources.value(key) == session)) return key;
  return {};
}
void AudioSession::close(const QString &key)
{
  closeTransport(key);
  m_sessions.remove(key);
  m_sources.remove(key);
  delete m_approvals.take(key).retry;
}
void AudioSession::closeTransport(const QString &key)
{
  const auto kind = key.section('/', 0, 0);
  const auto session = m_sessions.value(key).toString();
  const auto source = m_sources.value(key).toString();
  for (const auto &member : {session, source}) {
    auto grants = m_tickets.value(member).toObject();
    grants.remove(kind);
    if (grants.isEmpty()) m_tickets.remove(member); else m_tickets.insert(member, grants);
  }
  delete m_relays.take(key);
  delete m_links.take(key);
  m_active.remove(key);
}
void AudioSession::reset()
{
  for (const auto &key : m_sessions.keys()) close(key);
  discardParkedSpeaker(); m_speakerEpoch.clear();
  m_consumedTokens = {}; m_selected = {}; m_requests = {}; m_peers = {}; m_tickets = {};
}
void AudioSession::leave(const QString &session)
{
  for (const auto &key : m_sessions.keys())
    if (m_sessions.value(key) == session || m_sources.value(key) == session) close(key);
  m_peers.remove(session);
}
void AudioSession::identify(const QString &session, const QString &peer, QJsonObject requests)
{
  QJsonObject clean;
  for (const auto &kind : requests.keys()) {
    const auto r = requests.value(kind).toObject();
    if (validKind(kind) && !QUuid(r.value("id").toString()).isNull() && r.value("offer").isBool())
      clean.insert(kind, QJsonObject{{"id", r.value("id")}, {"offer", r.value("offer")}, {"source", r.value("source").toString().left(36)}});
  }
  const auto previous = m_peers.value(session).toObject().value("requests").toObject();
  for (const auto &kind : previous.keys()) {
    const auto key = routeFor(session, kind);
    if (!key.isEmpty() && clean.value(kind) != previous.value(kind)) close(key);
  }
  if (clean.isEmpty()) m_peers.remove(session);
  else m_peers.insert(session, QJsonObject{{"peer", peer}, {"requests", clean}});
}
void AudioSession::select(const QString &kind, const QString &device, bool server)
{
  if (!validKind(kind) || !supported() || m_selected.value(kind).toString() == device) return;
  const bool receive = device == "remote" || (device.startsWith("peer:") && !QUuid(device.mid(5)).isNull());
  bool valid = device.isEmpty() || (kind == "speaker" && device == "default") || (!server && m_virtual && receive);
  for (const auto &entry : m_devices) {
    const auto item = entry.toObject();
    if (item.value("id") == device && item.value("kind") == kind) valid = true;
  }
  if (!valid) return;
  if (!server && kind == "speaker") { discardParkedSpeaker(); m_speakerEpoch.clear(); }
  if (!server) close(kind);
  else for (const auto &key : m_approvals.keys())
    if (key.section('/', 0, 0) == kind && !m_approvals.value(key).device.isEmpty()) close(key);
  m_selected.remove(kind);
  m_requests.remove(kind);
  if (!device.isEmpty()) {
    m_selected.insert(kind, device);
    if (!server) m_requests.insert(kind, QJsonObject{{"id", QUuid::createUuid().toString(QUuid::WithoutBraces)}, {"offer", !receive}, {"source", device.startsWith("peer:") ? device.mid(5) : QString()}});
  }
}
AudioLink *AudioSession::create(const QString &key, const QString &kind, const QString &device, const QString &session, QProcess *warmSpeaker, int graceMs)
{
  auto *link = new AudioLink(kind, device, m_program, this, warmSpeaker, graceMs);
  link->sample = [this, key](QJsonObject stats) {
    if (m_approvals.contains(key)) {
      auto &approval = m_approvals[key];
      stats.insert("retries", approval.retries);
      if (approval.interruption.isValid() && stats.value("playedFrames").toInteger() > 0) {
        stats.insert("recoveryMs", approval.interruption.elapsed());
        approval.interruption.invalidate();
      }
    }
    if (metrics) metrics(key, stats);
  };
  m_links.insert(key, link);
  m_sessions.insert(key, session);
  link->active = [this, key] {
    m_active.insert(key, true);
    if (m_approvals.contains(key)) m_approvals[key].delayMs = 500;
    if (activated) activated(key);
    if (changed) changed();
  };
  link->failed = [this, key, link](const QString &message) {
    QTimer::singleShot(0, this, [this, key, guard = QPointer<AudioLink>(link), message] {
      if (!guard || m_links.value(key) != guard) return;
      if (m_approvals.contains(key)) { retryApproved(key, message); return; }
      if (validKind(key) && guard->authenticated()) m_consumedTokens.insert(key, m_sessions.value(key));
      if (key == "speaker") parkSpeaker();
      if (metrics) metrics(key, guard->metrics());
      close(key);
      if (error) error(key, message);
      if (changed) changed();
    });
  };
  return link;
}
void AudioSession::approve(const QString &session, const QString &kind, const QString &id, bool allow, const QString &pem)
{
  const auto request = m_peers.value(session).toObject().value("requests").toObject().value(kind).toObject();
  if (!validKind(kind) || request.isEmpty() || request.value("id") != id || !supported()) return;
  const auto current = routeFor(session, kind);
  if (!allow) { if (!current.isEmpty()) close(current); return; }
  if (!current.isEmpty()) return;
  const bool peerOffers = request.value("offer").toBool();
  const auto key = kind + "/" + (peerOffers ? QString("local") : session);
  if (m_sessions.contains(key)) return;
  const auto physical = peerOffers ? QString() : m_selected.value(kind).toString(kind == "speaker" ? "default" : "");
  const auto sourceId = request.value("source").toString();
  QString provider;
  if (!peerOffers && !sourceId.isEmpty()) {
    const auto sources = peerSources();
    for (const auto &key : sources.keys())
      if (key != session && sources.value(key).toObject().value("offers").toObject().value(kind) == sourceId) provider = key;
    if (provider.isEmpty() || !routeFor(provider, kind).isEmpty()) return;
  } else if ((peerOffers && !m_virtual) || (!peerOffers && physical.isEmpty())) return;
  m_sessions.insert(key, session);
  if (!provider.isEmpty()) m_sources.insert(key, provider);
  const auto device = provider.isEmpty() ? physical : QString();
  Approval approval;
  approval.requestId = id;
  approval.sourceId = sourceId;
  approval.device = device;
  approval.pem = pem;
  approval.epoch = QUuid::createUuid().toString(QUuid::WithoutBraces);
  m_approvals.insert(key, approval);
  if (!device.isEmpty() && kind == "speaker") m_selected.insert(kind, device);
  startApproved(key);
}

void AudioSession::retryApproved(const QString &key, const QString &reason)
{
  auto &approval = m_approvals[key];
  ++approval.retries;
  if (!approval.interruption.isValid()) approval.interruption.start();
  if (metrics && m_links.value(key)) metrics(key, m_links.value(key)->metrics());
  closeTransport(key);
  const auto kind = key.section('/', 0, 0);
  for (const auto &session : {m_sessions.value(key).toString(), m_sources.value(key).toString()}) {
    if (session.isEmpty()) continue;
    auto tickets = m_tickets.value(session).toObject();
    tickets.insert(kind, QJsonObject{{"id", session == m_sessions.value(key) ? approval.requestId : approval.sourceId},
                                    {"epoch", approval.epoch}, {"retrying", true}});
    m_tickets.insert(session, tickets);
  }
  if (!approval.retry) {
    approval.retry = new QTimer(this);
    approval.retry->setSingleShot(true);
    connect(approval.retry, &QTimer::timeout, this, [this, key] {
      startApproved(key);
      if (changed) changed();
    });
  }
  approval.retry->start(approval.delayMs);
  approval.delayMs = qMin(8000, approval.delayMs * 2);
  if (error) error(key, reason);
  if (changed) changed();
}

void AudioSession::startApproved(const QString &key)
{
  const auto approval = m_approvals.value(key);
  const auto kind = key.section('/', 0, 0);
  const auto session = m_sessions.value(key).toString();
  const auto provider = m_sources.value(key).toString();
  auto *consumerLink = create(key, kind, approval.device, session);
  if (!provider.isEmpty()) {
    auto *providerLink = new AudioLink(kind, {}, m_program, this);
    m_relays.insert(key, providerLink);
    providerLink->failed = consumerLink->failed;
    consumerLink->relayTo(providerLink, kind == "speaker");
    providerLink->relayTo(consumerLink, kind == "microphone");
    for (auto *link : {consumerLink, providerLink}) {
      const bool consumer = link == consumerLink;
      auto ticket = link->listen(approval.pem);
      if (ticket.isEmpty()) { retryApproved(key, tr("Não foi possível iniciar o canal TLS de áudio.")); return; }
      ticket.insert("epoch", approval.epoch);
      ticket.insert("id", consumer ? approval.requestId : approval.sourceId);
      const auto member = consumer ? session : provider;
      auto grants = m_tickets.value(member).toObject();
      grants.insert(kind, ticket);
      m_tickets.insert(member, grants);
    }
    return;
  }
  auto ticket = consumerLink->listen(approval.pem);
  if (ticket.isEmpty()) { retryApproved(key, tr("Não foi possível iniciar o canal TLS de áudio.")); return; }
  ticket.insert("epoch", approval.epoch);
  ticket.insert("id", approval.requestId);
  auto grants = m_tickets.value(session).toObject();
  grants.insert(kind, ticket);
  m_tickets.insert(session, grants);
}
void AudioSession::reconcile(const QString &host, const QJsonObject &tickets)
{
  for (const auto &kind : {QString("speaker"), QString("microphone")}) {
    const auto ticket = tickets.value(kind).toObject();
    const auto request = m_requests.value(kind).toObject();
    if (request.isEmpty() || ticket.isEmpty() || request.value("id") != ticket.value("id") || host.isEmpty()) {
      if (kind == "speaker") { discardParkedSpeaker(); m_speakerEpoch.clear(); }
      close(kind); m_consumedTokens.remove(kind); continue;
    }
    const auto epoch = ticket.value("epoch").toString();
    if (kind == "speaker" && m_speakerEpoch != epoch) {
      discardParkedSpeaker();
      close(kind);
      m_speakerEpoch = epoch;
    }
    if (ticket.value("retrying").toBool()) {
      if (kind == "speaker") parkSpeaker();
      close(kind);
      continue;
    }
    const auto token = ticket.value("token").toString();
    if (m_sessions.value(kind) == token || m_consumedTokens.value(kind) == token) continue;
    if (kind == "speaker") parkSpeaker();
    close(kind);
    const auto device = request.value("offer").toBool() ? m_selected.value(kind).toString() : QString();
    const int graceMs = qMax(0, m_speakerGrace.remainingTime());
    auto *link = create(kind, kind, device, token, kind == "speaker" ? releaseParkedSpeaker() : nullptr, graceMs);
    if (kind == "speaker" && device.isEmpty() && !epoch.isEmpty()) link->allowSpeakerGrace();
    if (!link->dial(host, ticket)) close(kind);
  }
}
