/*
 * Deskflow -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 Deskflow Developers
 * SPDX-FileCopyrightText: (C) 2012 - 2016 Synergy App Ltd
 * SPDX-FileCopyrightText: (C) 2002 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "server/ClientProxy1_0.h"

#include "base/IEventQueue.h"
#include "base/Log.h"
#include "deskflow/DeskflowException.h"
#include "deskflow/ProtocolUtil.h"
#include "io/IStream.h"

#include <QDateTime>
#include <cstring>
#include "deskflow/ipc/CoreIpc.h"
#include "deskflow/ipc/LayoutChannel.h"

//
// ClientProxy1_0
//

ClientProxy1_0::ClientProxy1_0(const std::string &name, deskflow::IStream *stream, IEventQueue *events)
    : ClientProxy(name, stream),
      m_events(events)
{
  // install event handlers
  m_events->addHandler(EventTypes::StreamInputReady, stream->getEventTarget(), [this](const auto &) { handleData(); });
  m_events->addHandler(EventTypes::StreamOutputError, stream->getEventTarget(), [this](const auto &) {
    handleWriteError();
  });
  m_events->addHandler(EventTypes::StreamInputShutdown, stream->getEventTarget(), [this](const auto &) {
    handleDisconnect();
  });
  m_events->addHandler(EventTypes::StreamInputFormatError, stream->getEventTarget(), [this](const auto &) {
    handleDisconnect();
  });
  m_events->addHandler(EventTypes::StreamOutputShutdown, stream->getEventTarget(), [this](const auto &) {
    handleWriteError();
  });
  m_events->addHandler(EventTypes::Timer, this, [this](const auto &) { handleFlatline(); });

  setHeartbeatRate(kHeartRate, kHeartRate * kHeartBeatsUntilDeath);

  LOG_VERBOSE("querying client \"%s\" info", getName().c_str());
  ProtocolUtil::writef(getStream(), kMsgQInfo);
}

ClientProxy1_0::~ClientProxy1_0()
{
  removeHandlers();
}

void ClientProxy1_0::disconnect()
{
  removeHandlers();
  getStream()->close();
  m_events->addEvent(Event(EventTypes::ClientProxyDisconnected, getEventTarget()));
}

void ClientProxy1_0::removeHandlers()
{
  using enum EventTypes;
  // uninstall event handlers
  m_events->removeHandler(StreamInputReady, getStream()->getEventTarget());
  m_events->removeHandler(StreamOutputError, getStream()->getEventTarget());
  m_events->removeHandler(StreamInputShutdown, getStream()->getEventTarget());
  m_events->removeHandler(StreamOutputShutdown, getStream()->getEventTarget());
  m_events->removeHandler(StreamInputFormatError, getStream()->getEventTarget());
  m_events->removeHandler(Timer, this);

  // remove timer
  removeHeartbeatTimer();
  updateInputGrant(false);
}

void ClientProxy1_0::addHeartbeatTimer()
{
  if (m_heartbeatAlarm > 0.0) {
    m_heartbeatTimer = m_events->newOneShotTimer(m_heartbeatAlarm, this);
  }
}

void ClientProxy1_0::removeHeartbeatTimer()
{
  if (m_heartbeatTimer != nullptr) {
    m_events->deleteTimer(m_heartbeatTimer);
    m_heartbeatTimer = nullptr;
  }
}

void ClientProxy1_0::resetHeartbeatTimer()
{
  // reset the alarm
  removeHeartbeatTimer();
  addHeartbeatTimer();
}

void ClientProxy1_0::resetHeartbeatRate()
{
  setHeartbeatRate(kHeartRate, kHeartRate * kHeartBeatsUntilDeath);
}

void ClientProxy1_0::setHeartbeatRate(double, double alarm)
{
  m_heartbeatAlarm = alarm;
}

void ClientProxy1_0::handleData()
{
  // handle messages until there are no more.  first read message code.
  uint8_t code[4];
  uint32_t n = getStream()->read(code, 4);
  while (n != 0) {
    // verify we got an entire code
    if (n != 4) {
      LOG_ERR("incomplete message from \"%s\": %d bytes", getName().c_str(), n);
      disconnect();
      return;
    }

    // parse message
    try {
      LOG_VERBOSE("msg from \"%s\": %c%c%c%c", getName().c_str(), code[0], code[1], code[2], code[3]);
      if (!(this->*m_parser)(code)) {
        LOG(
            (CLOG_ERR "invalid message from client \"%s\": %c%c%c%c", getName().c_str(), code[0], code[1], code[2],
             code[3])
        );
        // not possible to determine message boundaries
        // read the whole stream to discard unkonwn data
        while (getStream()->read(nullptr, 4))
          ;
      }
    } catch (const BadClientException &e) {
      LOG_ERR("protocol error from client \"%s\": %s", getName().c_str(), e.what());
      disconnect();
      return;
    }

    // next message
    n = getStream()->read(code, 4);
  }

  // restart heartbeat timer
  resetHeartbeatTimer();
}

bool ClientProxy1_0::parseHandshakeMessage(const uint8_t *code)
{
  if (memcmp(code, kMsgCNoop, 4) == 0) {
    // discard no-ops
    LOG_VERBOSE("no-op from", getName().c_str());
    return true;
  } else if (memcmp(code, kMsgDInfo, 4) == 0) {
    // future messages get parsed by parseMessage
    m_parser = &ClientProxy1_0::parseMessage;
    if (recvInfo()) {
      m_events->addEvent(Event(EventTypes::ClientProxyReady, getEventTarget()));
      addHeartbeatTimer();
      return true;
    }
  }
  return false;
}

bool ClientProxy1_0::hasInputGrant(const QJsonObject &snapshot) const
{
  return sharedInput && m_layoutAuthenticated && !m_inputOffer.isEmpty() &&
         snapshot.value("inputGrants").toObject().value(m_layoutSession).toString() == m_inputOffer;
}

void ClientProxy1_0::updateInputDevices(int mask)
{
  const int paused = m_activeDevices & ~mask;
  m_activeDevices = mask;
  if (paused && sharedInput) sharedInput({deskonnect::input::PauseDevices, paused});
}

void ClientProxy1_0::updateInputGrant(bool granted)
{
  if (granted) m_inputLease.start();
  if (m_inputGranted == granted) return;
  m_inputGranted = granted;
  if (granted) {
    sharedInput({deskonnect::input::Granted});
    m_inputWatch = m_events->newTimer(0.25, nullptr);
    m_events->addHandler(EventTypes::Timer, m_inputWatch, [this](const auto &) {
      const auto snapshot = deskonnect::layout::snapshot();
      if (!hasInputGrant(snapshot) || m_inputLease.hasExpired(4000)) updateInputGrant(false);
      else updateInputDevices(m_offeredDevices & snapshot.value("inputMasks").toObject().value(m_layoutSession).toInt(3));
    });
  } else {
    m_activeDevices = 0;
    if (sharedInput) sharedInput({deskonnect::input::Release});
    m_events->removeHandler(EventTypes::Timer, m_inputWatch);
    m_events->deleteTimer(m_inputWatch);
    m_inputWatch = nullptr;
  }
}

void ClientProxy1_0::sendFeedback(const QJsonObject &state)
{
  if (m_feedbackVersion == 0) return;
  if (m_feedbackVersion < 2 && (state.value("kind") == "switch" || state.value("phase") == "out")) return;
  const auto wire = deskonnect::layout::encode({{"feedback", state}}).toStdString();
  ProtocolUtil::writef(getStream(), "KMLS%s", &wire);
}

void ClientProxy1_0::sendSelector(const QJsonObject &state)
{
  if (!m_selectorSupported) return;
  const auto wire = deskonnect::layout::encode({{"selector", state}}).toStdString();
  if (wire.size() <= deskonnect::layout::maxPayload) ProtocolUtil::writef(getStream(), "KMLS%s", &wire);
}

bool ClientProxy1_0::parseMessage(const uint8_t *code)
{
  using namespace deskonnect::input;
  if (memcmp(code, packet, 4) == 0 && m_layoutAuthenticated && sharedInput) {
    uint8_t kind;
    Input input{};
    ProtocolUtil::readf(getStream(), packet + 4, &kind, &input.x, &input.y, &input.button, &input.mask);
    const auto snapshot = deskonnect::layout::snapshot();
    if (m_inputGranted && hasInputGrant(snapshot) &&
        kind >= Motion && kind <= Repeat) {
      input.kind = static_cast<Kind>(kind);
      const int allowed = snapshot.value("inputMasks").toObject().value(m_layoutSession).toInt(3);
      if (allowed & m_activeDevices & deviceFor(input.kind)) sharedInput(input);
    }
    return true;
  }
  if (memcmp(code, "KMLQ", 4) == 0 && !m_layoutPeer.empty()) {
    std::string wire;
    if (!ProtocolUtil::readBoundedString(getStream(), wire, 2048)) return false;
    auto map = deskonnect::layout::snapshot();
    if (map.isEmpty()) return true;
    const auto peer = QString::fromStdString(m_layoutPeer);
    map.insert("peer", peer);
    map.insert("receipt", map.take("receipts").toObject().value(m_layoutSession));
    const int selected = map.take("inputMasks").toObject().value(m_layoutSession).toInt(3);
    map.remove("localDevices");
    auto grants = map.take("inputGrants").toObject();
    const auto tickets = map.take("audioTickets").toObject().value(m_layoutSession).toObject();
    const bool eligible = m_layoutAuthenticated && !map.value("external").toBool();
    const bool manager = map.take("managers").toObject().value(m_layoutSession).toString() == peer && eligible;
    map.insert("canRequestManager", eligible);
    map.insert("editable", manager);
    const auto incoming = deskonnect::layout::decode(QString::fromStdString(wire));
    if (incoming.value("action") == "identify") {
      m_audioCapable = eligible && incoming.value("audioVersion").toInt() == 1;
      const auto requests = m_audioCapable ? incoming.value("audioRequests").toObject() : QJsonObject{};
      if (requests != m_audioRequests) {
        m_audioRequests = requests;
        ipcSendToClient("audioRequests", deskonnect::layout::encode({{"requests", requests}, {"session", m_layoutSession}, {"peer", peer}}));
      }
    }
    if (m_audioCapable && eligible && map.contains("audioOffers")) map.insert("audioTickets", tickets);
    else { map.remove("audioOffers"); map.remove("audioSources"); }
    if (m_layoutAuthenticated && sharedInput && incoming.value("action") == "identify") {
      auto offer = incoming.value("inputOffer").toString();
      if (QUuid(offer).isNull()) offer.clear();
      const int devices = incoming.value("offeredDevices").toInt(3) & 3;
      if (offer != m_inputOffer || devices != m_offeredDevices) {
        m_offeredDevices = devices;
        m_inputOffer = offer;
        ipcSendToClient("inputOffer", deskonnect::layout::encode({{"offer", offer}, {"offeredDevices", devices}, {"session", m_layoutSession}, {"peer", peer}}));
      }
    }
    const bool granted = m_layoutAuthenticated && sharedInput && !m_inputOffer.isEmpty() &&
                         grants.value(m_layoutSession).toString() == m_inputOffer;
    updateInputGrant(granted);
    updateInputDevices(granted ? selected & m_offeredDevices : 0);
    map.insert("activeDevices", m_activeDevices);
    map.insert("inputSupported", m_layoutAuthenticated && bool(sharedInput));
    map.insert("inputGranted", granted ? m_inputOffer : QString{});
    if (map.value("machineDetails").toBool() && incoming.value("action") == "identify") {
      m_feedbackVersion = incoming.value("feedback").toBool() ? incoming.value("feedbackVersion").toInt(1) : 0;
      m_selectorSupported = incoming.value("selector").toBool();
      QJsonObject info{{"monitor", incoming.value("monitor").toObject()}, {"os", incoming.value("os").toString().left(16)},
                             {"hostname", incoming.value("hostname").toString().left(253)},
                             {"user", incoming.value("user").toString().left(64)}, {"peer", peer}};
      const auto product = incoming.value("product").toString();
      if (product == "deskonnect" || product == "synergy" || product == "deskflow")
        info.insert("product", product);
      if (info != m_peerDetails && (!m_lastIdentification.isValid() || m_lastIdentification.hasExpired(400))) {
        m_lastIdentification.start();
        m_peerDetails = info;
        ipcSendToClient("layoutDetails", deskonnect::layout::encode(info));
      }
    } else if (!wire.empty() && eligible && (!m_lastMove.isValid() || m_lastMove.hasExpired(500))) {
      m_lastMove.start();
      auto move = incoming;
      move.insert("peer", peer); // Never take the sender name from the request.
      move.insert("session", m_layoutSession);
      if (move.value("action") == "requestManager" || (manager && move.value("action") == "moveScreen"))
        ipcSendToClient("requestedLayout", deskonnect::layout::encode(move));
    }
    const auto encoded = deskonnect::layout::encode(map);
    if (encoded != m_lastLayout && encoded.size() <= deskonnect::layout::maxPayload) {
      map.insert("sentAt", QDateTime::currentMSecsSinceEpoch());
      const auto timestamped = deskonnect::layout::encode(map);
      auto payload = (timestamped.size() <= deskonnect::layout::maxPayload ? timestamped : encoded).toStdString();
      ProtocolUtil::writef(getStream(), "KMLS%s", &payload);
      m_lastLayout = encoded;
    } else if (granted) {
      const auto lease = deskonnect::layout::encode({{"inputLease", m_inputOffer}}).toStdString();
      ProtocolUtil::writef(getStream(), "KMLS%s", &lease);
    }
    return true;
  }
  if (memcmp(code, kMsgDInfo, 4) == 0) {
    if (recvInfo()) {
      m_events->addEvent(Event(EventTypes::ComputerShapeChanged, getEventTarget()));
      return true;
    }
    return false;
  } else if (memcmp(code, kMsgCNoop, 4) == 0) {
    // discard no-ops
    LOG_VERBOSE("no-op from", getName().c_str());
    return true;
  } else if (memcmp(code, kMsgCClipboard, 4) == 0) {
    return recvGrabClipboard();
  } else if (memcmp(code, kMsgDClipboard, 4) == 0) {
    return recvClipboard();
  }
  return false;
}

void ClientProxy1_0::handleDisconnect()
{
  LOG_DEBUG("client \"%s\" has disconnected", getName().c_str());
  disconnect();
}

void ClientProxy1_0::handleWriteError()
{
  LOG_WARN("error writing to client \"%s\"", getName().c_str());
  disconnect();
}

void ClientProxy1_0::handleFlatline()
{
  // didn't get a heartbeat fast enough.  assume client is dead.
  LOG_DEBUG("client \"%s\" is dead", getName().c_str());
  disconnect();
}

bool ClientProxy1_0::getClipboard(ClipboardID id, IClipboard *clipboard) const
{
  Clipboard::copy(clipboard, &m_clipboard[id].m_clipboard);
  return true;
}

void ClientProxy1_0::getShape(int32_t &x, int32_t &y, int32_t &w, int32_t &h) const
{
  x = m_info.m_x;
  y = m_info.m_y;
  w = m_info.m_w;
  h = m_info.m_h;
}

void ClientProxy1_0::getCursorPos(int32_t &x, int32_t &y) const
{
  // note -- this returns the cursor pos from when we last got client info
  x = m_info.m_mx;
  y = m_info.m_my;
}

void ClientProxy1_0::enter(int32_t xAbs, int32_t yAbs, uint32_t seqNum, KeyModifierMask mask, bool)
{
  LOG_VERBOSE("send enter to \"%s\", %d,%d %d %04x", getName().c_str(), xAbs, yAbs, seqNum, mask);
  ProtocolUtil::writef(getStream(), kMsgCEnter, xAbs, yAbs, seqNum, mask);
}

bool ClientProxy1_0::leave()
{
  LOG_VERBOSE("send leave to \"%s\"", getName().c_str());
  ProtocolUtil::writef(getStream(), kMsgCLeave);

  // we can never prevent the user from leaving
  return true;
}

void ClientProxy1_0::setClipboard(ClipboardID id, const IClipboard *clipboard)
{
  // ignore -- deprecated in protocol 1.0
}

void ClientProxy1_0::grabClipboard(ClipboardID id)
{
  LOG_DEBUG("send grab clipboard %d to \"%s\"", id, getName().c_str());
  ProtocolUtil::writef(getStream(), kMsgCClipboard, id, 0);

  // this clipboard is now dirty
  m_clipboard[id].m_dirty = true;
}

void ClientProxy1_0::setClipboardDirty(ClipboardID id, bool dirty)
{
  m_clipboard[id].m_dirty = dirty;
}

void ClientProxy1_0::keyDown(KeyID key, KeyModifierMask mask, KeyButton, const std::string &)
{
  LOG_VERBOSE("send key down to \"%s\" id=%d, mask=0x%04x", getName().c_str(), key, mask);
  ProtocolUtil::writef(getStream(), kMsgDKeyDown1_0, key, mask);
}

void ClientProxy1_0::keyRepeat(KeyID key, KeyModifierMask mask, int32_t count, KeyButton, const std::string &)
{
  LOG_VERBOSE("send key repeat to \"%s\" id=%d, mask=0x%04x, count=%d", getName().c_str(), key, mask, count);
  ProtocolUtil::writef(getStream(), kMsgDKeyRepeat1_0, key, mask, count);
}

void ClientProxy1_0::keyUp(KeyID key, KeyModifierMask mask, KeyButton)
{
  LOG_VERBOSE("send key up to \"%s\" id=%d, mask=0x%04x", getName().c_str(), key, mask);
  ProtocolUtil::writef(getStream(), kMsgDKeyUp1_0, key, mask);
}

void ClientProxy1_0::mouseDown(ButtonID button)
{
  LOG_VERBOSE("send mouse down to \"%s\" id=%d", getName().c_str(), button);
  ProtocolUtil::writef(getStream(), kMsgDMouseDown, button);
}

void ClientProxy1_0::mouseUp(ButtonID button)
{
  LOG_VERBOSE("send mouse up to \"%s\" id=%d", getName().c_str(), button);
  ProtocolUtil::writef(getStream(), kMsgDMouseUp, button);
}

void ClientProxy1_0::mouseMove(int32_t xAbs, int32_t yAbs)
{
  LOG_VERBOSE("send mouse move to \"%s\" %d,%d", getName().c_str(), xAbs, yAbs);
  ProtocolUtil::writef(getStream(), kMsgDMouseMove, xAbs, yAbs);
}

void ClientProxy1_0::mouseRelativeMove(int32_t, int32_t)
{
  // ignore -- not supported in protocol 1.0
}

void ClientProxy1_0::mouseWheel(int32_t, int32_t yDelta)
{
  // clients prior to 1.3 only support the y axis
  LOG_VERBOSE("send mouse wheel to \"%s\" %+d", getName().c_str(), yDelta);
  ProtocolUtil::writef(getStream(), kMsgDMouseWheel1_0, yDelta);
}

void ClientProxy1_0::sendDragInfo(uint32_t, const char *, size_t)
{
  // ignore -- not supported in protocol 1.0
  LOG_DEBUG("draggingInfoSending not supported");
}

void ClientProxy1_0::fileChunkSending(uint8_t, char *, size_t)
{
  // ignore -- not supported in protocol 1.0
  LOG_DEBUG("fileChunkSending not supported");
}

std::string ClientProxy1_0::getSecureInputApp() const
{
  // ignore -- not supported on clients
  LOG_DEBUG("getSecureInputApp not supported");
  return "";
}

void ClientProxy1_0::secureInputNotification(const std::string &) const
{
  // ignore -- not supported in protocol 1.0
  LOG_DEBUG("secureInputNotification not supported");
}

void ClientProxy1_0::screensaver(bool on)
{
  LOG_VERBOSE("send screen saver to \"%s\" on=%d", getName().c_str(), on ? 1 : 0);
  ProtocolUtil::writef(getStream(), kMsgCScreenSaver, on ? 1 : 0);
}

void ClientProxy1_0::resetOptions()
{
  LOG_VERBOSE("send reset options to \"%s\"", getName().c_str());
  ProtocolUtil::writef(getStream(), kMsgCResetOptions);

  // reset heart rate and death
  resetHeartbeatRate();
  removeHeartbeatTimer();
  addHeartbeatTimer();
}

void ClientProxy1_0::setOptions(const OptionsList &options)
{
  LOG_VERBOSE("send set options to \"%s\" size=%d", getName().c_str(), options.size());
  if (options.size() % 2 != 0) {
    LOG_ERR("options are the incorrect size, not sending");
    return;
  }

  ProtocolUtil::writef(getStream(), kMsgDSetOptions, &options);

  // check options
  for (uint32_t i = 0, n = (uint32_t)options.size(); i < n; i += 2) {
    if (options[i] == kOptionHeartbeat) {
      double rate = 1.0e-3 * static_cast<double>(options[i + 1]);
      if (rate <= 0.0) {
        rate = -1.0;
      }
      setHeartbeatRate(rate, rate * kHeartBeatsUntilDeath);
      removeHeartbeatTimer();
      addHeartbeatTimer();
    }
  }
}

bool ClientProxy1_0::recvInfo()
{
  // parse the message
  int16_t x;
  int16_t y;
  int16_t w;
  int16_t h;
  int16_t dummy1;
  int16_t mx;
  int16_t my;
  if (!ProtocolUtil::readf(getStream(), kMsgDInfo + 4, &x, &y, &w, &h, &dummy1, &mx, &my)) {
    return false;
  }
  LOG_DEBUG("received client \"%s\" info shape=%d,%d %dx%d at %d,%d", getName().c_str(), x, y, w, h, mx, my);

  // validate
  if (w <= 0 || h <= 0) {
    return false;
  }
  if (mx < x || mx >= x + w || my < y || my >= y + h) {
    mx = x + w / 2;
    my = y + h / 2;
  }

  // save
  m_info.m_x = x;
  m_info.m_y = y;
  m_info.m_w = w;
  m_info.m_h = h;
  m_info.m_mx = mx;
  m_info.m_my = my;

  // acknowledge receipt
  LOG_VERBOSE("send info ack to \"%s\"", getName().c_str());
  ProtocolUtil::writef(getStream(), kMsgCInfoAck);
  return true;
}

bool ClientProxy1_0::recvClipboard()
{
  // deprecated in protocol 1.0
  return false;
}

bool ClientProxy1_0::recvGrabClipboard()
{
  // parse message
  ClipboardID id;
  uint32_t seqNum;
  if (!ProtocolUtil::readf(getStream(), kMsgCClipboard + 4, &id, &seqNum)) {
    return false;
  }
  LOG_DEBUG("received client \"%s\" grabbed clipboard %d seqnum=%d", getName().c_str(), id, seqNum);

  // validate
  if (id >= kClipboardEnd) {
    return false;
  }

  // notify
  auto *info = new ClipboardInfo;
  info->m_id = id;
  info->m_sequenceNumber = seqNum;
  m_events->addEvent(Event(EventTypes::ClipboardGrabbed, getEventTarget(), info));

  return true;
}
