/*
 * Deskflow -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 Deskflow Developers.
 * SPDX-FileCopyrightText: (C) 2012 Synergy App Ltd
 * SPDX-FileCopyrightText: (C) 2002 Chris Schoeneman
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "server/Server.h"
#include "common/Settings.h"
#include <QJsonArray>

#include "base/IEventQueue.h"
#include "base/Log.h"
#include "deskflow/AppUtil.h"
#include "deskflow/Computer.h"
#include "deskflow/DeskflowException.h"
#include "deskflow/IPlatformComputer.h"
#include "deskflow/OptionTypes.h"
#include "deskflow/PacketStreamFilter.h"
#include "deskflow/ProtocolTypes.h"
#include "deskflow/StreamChunker.h"
#include "deskflow/ipc/CoreIpc.h"
#include "net/TCPSocket.h"
#include "net/SecureSocket.h"
#include "server/ClientListener.h"
#include "server/ClientProxy.h"
#include "server/ClientProxy1_0.h"
#include "deskflow/ipc/LayoutChannel.h"
#include "server/ClientProxyUnknown.h"
#include "server/PrimaryClient.h"

#ifdef _WIN32
#include <algorithm>
#include <array>
#endif
#include <QScopedValueRollback>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>

using namespace deskflow::server;

//
// Server
//

Server::Server(ServerConfig &config, PrimaryClient *primaryClient, deskflow::Computer *computer, IEventQueue *events)
    : m_primaryClient(primaryClient),
      m_active(primaryClient),
      m_config(&config),
      m_inputFilter(config.getInputFilter()),
      m_computer(computer),
      m_events(events)
{
  // must have a primary client and it must have a canonical name
  assert(m_primaryClient != nullptr);
  assert(config.isComputer(primaryClient->getName()));
  assert(m_computer != nullptr);

  std::string primaryName = getName(primaryClient);

  // clear clipboards
  for (auto &clipboard : m_clipboards) {
    clipboard.m_clipboardOwner = primaryName;
    clipboard.m_clipboardSeqNum = m_seqNum;
    if (clipboard.m_clipboard.open(0)) {
      clipboard.m_clipboard.empty();
      clipboard.m_clipboard.close();
    }
    clipboard.m_clipboardData = clipboard.m_clipboard.marshall();
  }

  // A pause releases only the keys or buttons held by the server itself.
  m_events->addHandler(EventTypes::ServerMousePaused, m_events->getSystemTarget(), [this](const Event &) {
    releaseInputs(m_primaryClient, nullptr, deskonnect::input::Mouse);
  });
  m_events->addHandler(EventTypes::ServerKeyboardPaused, m_events->getSystemTarget(), [this](const Event &) {
    releaseInputs(m_primaryClient, nullptr, deskonnect::input::Keyboard);
    for (const auto &[targetButton, key] : m_broadcastKeys)
      targetButton.first->keyUp(key, 0, targetButton.second);
    m_broadcastKeys.clear();
  });
  // install event handlers
  m_events->addHandler(EventTypes::Timer, this, [this](const auto &) { handleSwitchWaitTimeout(); });
  m_events->addHandler(EventTypes::KeyStateKeyDown, m_inputFilter, [this](const auto &e) { handleKeyDownEvent(e); });
  m_events->addHandler(EventTypes::KeyStateKeyUp, m_inputFilter, [this](const auto &e) { handleKeyUpEvent(e); });
  m_events->addHandler(EventTypes::KeyStateKeyRepeat, m_inputFilter, [this](const auto &e) {
    handleKeyRepeatEvent(e);
  });
  m_events->addHandler(EventTypes::PrimaryComputerButtonDown, m_inputFilter, [this](const auto &e) {
    handleButtonDownEvent(e);
  });
  m_events->addHandler(EventTypes::PrimaryComputerButtonUp, m_inputFilter, [this](const auto &e) {
    handleButtonUpEvent(e);
  });
  m_events->addHandler(
      EventTypes::PrimaryComputerMotionOnPrimary, m_primaryClient->getEventTarget(),
      [this](const auto &e) { handleMotionPrimaryEvent(e); }
  );
  m_events->addHandler(
      EventTypes::PrimaryComputerMotionOnSecondary, m_primaryClient->getEventTarget(),
      [this](const auto &e) { handleMotionSecondaryEvent(e); }
  );
  m_events->addHandler(EventTypes::PrimaryComputerWheel, m_primaryClient->getEventTarget(), [this](const auto &e) {
    handleWheelEvent(e);
  });
  m_events->addHandler(
      EventTypes::PrimaryScreenSaverActivated, m_primaryClient->getEventTarget(),
      [this](const auto &) { onScreensaver(true); }
  );
  m_events->addHandler(
      EventTypes::PrimaryScreenSaverDeactivated, m_primaryClient->getEventTarget(),
      [this](const auto &) { onScreensaver(false); }
  );
  m_events->addHandler(EventTypes::ServerSwitchToComputer, m_inputFilter, [this](const auto &e) {
    handleSwitchToComputerEvent(e);
  });
  m_events->addHandler(EventTypes::ServerSwitchInDirection, m_inputFilter, [this](const auto &e) {
    handleSwitchInDirectionEvent(e);
  });
  m_events->addHandler(EventTypes::ServerToggleComputer, m_inputFilter, [this](const auto &e) {
    handleToggleComputerEvent(e);
  });
  m_events->addHandler(EventTypes::ServerKeyboardBroadcast, m_inputFilter, [this](const auto &e) {
    handleKeyboardBroadcastEvent(e);
  });
  m_events->addHandler(EventTypes::ServerLockCursorToComputer, m_inputFilter, [this](const auto &e) {
    handleLockCursorToComputerEvent(e);
  });
  m_events->addHandler(EventTypes::PrimaryComputerFakeInputBegin, m_inputFilter, [this](const auto &) {
    m_primaryClient->fakeInputBegin();
  });
  m_events->addHandler(EventTypes::PrimaryComputerFakeInputEnd, m_inputFilter, [this](const auto &) {
    m_primaryClient->fakeInputEnd();
  });

  m_events->addHandler(EventTypes::ServerSelectorPress, m_inputFilter, [this](const Event &event) {
    armSelector(static_cast<const IPlatformComputer::KeyInfo *>(event.getData())->m_mask);
  });
  m_events->addHandler(EventTypes::ServerSelectorRelease, m_inputFilter, [this](const Event &) { finishSelector(true); });
  m_events->addHandler(EventTypes::PrimaryComputerHotkeyDown, m_inputFilter, [this](const Event &event) {
    auto id = static_cast<const IPlatformComputer::HotKeyInfo *>(event.getData())->m_id;
    if (auto it = m_selectorKeys.find(id); it != m_selectorKeys.end()) navigateSelector(it->second);
  });
  m_screenNumbers = Settings::value("navigation/numbers").toMap();
  // add connection
  addClient(m_primaryClient);

  // set initial configuration
  setConfig(config);

  // If we are using libportal, we need to set the primary client first.
  // This enables the rules of the primary client. The hotkeys are then enabled in EiComputer.cpp after the rules
  // registered them.
#if WINAPI_LIBPORTAL
  // enable primary client
  m_inputFilter->setPrimaryClient(m_primaryClient);
  m_primaryClient->enable();
  // If we are on Mac, X11 or Windows, we need a key map, which is created in computer->enable().
  // So we need to enable the computer first, then enable the primary client.
#else
  m_primaryClient->enable();
  m_inputFilter->setPrimaryClient(m_primaryClient);
#endif
  // Determine if scroll lock is already set. If so, lock the cursor to the
  // primary computer (unless the user has disabled lock to computer in config)
  if (!m_disableLockToComputer && (m_primaryClient->getToggleMask() & KeyModifierScrollLock)) {
    LOG_INFO("scroll lock is on, locking cursor to computer");
    m_lockedToComputer = true;
  } else if (m_defaultLockToComputerState) {
    LOG_INFO("default computer lock is on, locking cursor to computer");
    m_lockedToComputer = true;
  }
  publishFocus();
}

Server::~Server()
{
  finishSelector(false);
  m_events->removeHandler(EventTypes::ServerSelectorPress, m_inputFilter);
  m_events->removeHandler(EventTypes::ServerSelectorRelease, m_inputFilter);
  m_events->removeHandler(EventTypes::PrimaryComputerHotkeyDown, m_inputFilter);
  m_events->removeHandler(EventTypes::ServerMousePaused, m_events->getSystemTarget());
  m_events->removeHandler(EventTypes::ServerKeyboardPaused, m_events->getSystemTarget());
  // remove event handlers and timers
  using enum EventTypes;
  m_events->removeHandler(KeyStateKeyDown, m_inputFilter);
  m_events->removeHandler(KeyStateKeyUp, m_inputFilter);
  m_events->removeHandler(KeyStateKeyRepeat, m_inputFilter);
  m_events->removeHandler(PrimaryComputerButtonDown, m_inputFilter);
  m_events->removeHandler(PrimaryComputerButtonUp, m_inputFilter);
  m_events->removeHandler(PrimaryComputerMotionOnPrimary, m_primaryClient->getEventTarget());
  m_events->removeHandler(PrimaryComputerMotionOnSecondary, m_primaryClient->getEventTarget());
  m_events->removeHandler(PrimaryComputerWheel, m_primaryClient->getEventTarget());
  m_events->removeHandler(PrimaryScreenSaverActivated, m_primaryClient->getEventTarget());
  m_events->removeHandler(PrimaryScreenSaverDeactivated, m_primaryClient->getEventTarget());
  m_events->removeHandler(PrimaryComputerFakeInputBegin, m_inputFilter);
  m_events->removeHandler(PrimaryComputerFakeInputEnd, m_inputFilter);
  m_events->removeHandler(Timer, this);
  stopSwitch();

  try {
    // force immediate disconnection of secondary clients
    disconnect();
  } catch (std::exception &e) { // NOSONAR
    LOG_ERR("failed to disconnect: %s", e.what());
  }

  for (auto index = m_oldClients.begin(); index != m_oldClients.end(); ++index) {
    BaseClientProxy *client = index->first;
    m_events->deleteTimer(index->second);
    m_events->removeHandler(Timer, client);
    m_events->removeHandler(ClientProxyDisconnected, client);
    delete client;
  }

  // See at Server::Server for why we do this in this order.
#if WINAPI_LIBPORTAL
  // disable and disconnect primary client
  m_primaryClient->disable();
  // remove input filter
  m_inputFilter->setPrimaryClient(nullptr);
#else
  m_inputFilter->setPrimaryClient(nullptr);
  m_primaryClient->disable();
#endif
  removeClient(m_primaryClient);
}

size_t Server::getMaximumClipboardSizeBytes() const
{
  return m_maximumClipboardSize * 1024;
}

bool Server::applyLayout(ServerConfig &candidate)
{
  if (!m_config->replaceLinks(candidate)) return false;
  stopSwitch();
  m_primaryClient->reconfigure(getActivePrimarySides());
  return true;
}

bool Server::setConfig(const ServerConfig &config)
{
  // refuse configuration if it doesn't include the primary computer
  if (!config.isComputer(m_primaryClient->getName())) {
    return false;
  }

  // close clients that are connected but being dropped from the
  // configuration.
  closeClients(config);

  // cut over
  processOptions();

  // add ScrollLock as a hotkey to lock to the computer.  this was a
  // built-in feature in earlier releases and is now supported via
  // the user configurable hotkey mechanism.  if the user has already
  // registered ScrollLock for something else then that will win but
  // we will unfortunately generate a warning.  if the user has
  // configured a LockCursorToComputerAction then we don't add
  // ScrollLock as a hotkey.
  if (!m_disableLockToComputer && !m_config->hasLockToComputerAction()) {
    IPlatformComputer::KeyInfo *key = IPlatformComputer::KeyInfo::alloc(kKeyScrollLock, 0, 0, 0);
    InputFilter::Rule rule(new InputFilter::KeystrokeCondition(m_events, key));
    rule.adoptAction(new InputFilter::LockCursorToComputerAction(m_events), true);
    m_inputFilter->addFilterRule(rule);
  }

  // tell primary computer about reconfiguration
  m_primaryClient->reconfigure(getActivePrimarySides());

  // tell all (connected) clients about current options
  for (ClientList::const_iterator index = m_clients.begin(); index != m_clients.end(); ++index) {
    BaseClientProxy *client = index->second;
    sendOptions(client);
  }

  return true;
}

void Server::adoptClient(BaseClientProxy *client)
{
  assert(client != nullptr);

  // watch for client disconnection
  m_events->addHandler(EventTypes::ClientProxyDisconnected, client, [this, client](const auto &) {
    handleClientDisconnected(client);
  });

  // name must be in our configuration
  if (!m_config->isComputer(client->getName())) {
    LOG_WARN("unrecognised client name \"%s\", check server config", client->getName().c_str());
    ipcSendToClient("unrecognisedClient", QString::fromStdString(client->getName()));
    closeClient(client, kMsgEUnknown);
    return;
  }

  // add client to client list
  if (!addClient(client)) {
    // can only have one computer with a given name at any given time
    LOG_WARN("a client with name \"%s\" is already connected", getName(client).c_str());
    closeClient(client, kMsgEBusy);
    return;
  }
  LOG_DEBUG("client \"%s\" has connected", getName(client).c_str());
  ipcSendConnectionState(deskflow::core::ConnectionState::Connected);
  sendConnectedClientsIpc();
  const auto product = SecureSocket::peerProductHint(client->getStream());
  if (!product.isEmpty())
    ipcSendToClient("clientProduct", deskonnect::layout::encode({{"peer", QString::fromStdString(getName(client))}, {"product", product}}));

  if (auto *peer = dynamic_cast<ClientProxy1_0 *>(client); peer && m_computer->canShareInput())
    peer->sharedInput = [this, client](auto input) { routeInput(client, input); };
  // send configuration options to client
  sendOptions(client);

  // activate computer saver on new client if active on the primary computer
  if (m_activeSaver != nullptr) {
    client->screensaver(true);
  }

  // send notification
  auto *info = new Server::ComputerConnectedInfo(getName(client));
  m_events->addEvent(Event(EventTypes::ServerConnected, m_primaryClient->getEventTarget(), info));
}

void Server::disconnect()
{
  // close all secondary clients
  if (m_clients.size() > 1 || !m_oldClients.empty()) {
    Config emptyConfig(m_events);
    closeClients(emptyConfig);
  } else {
    m_events->addEvent(Event(EventTypes::ServerDisconnected, this));
  }
}

std::string Server::protocolString() const
{
  if (m_protocol == NetworkProtocol::Unknown)
    throw InvalidProtocolException();
  return networkProtocolToName(m_protocol).toStdString();
}

uint32_t Server::getNumClients() const
{
  return (int32_t)m_clients.size();
}

void Server::getClients(std::vector<std::string> &list) const
{
  list.clear();
  for (auto index = m_clients.begin(); index != m_clients.end(); ++index) {
    list.push_back(index->first);
  }
}

void Server::sendConnectedClientsIpc() const
{
  const auto primaryName = getName(m_primaryClient);
  QStringList clientList;
  for (const auto &[name, _] : m_clients) {
    if (name != primaryName) {
      clientList.append(QString::fromStdString(name));
    }
  }
  ipcSendToClient("connectedClients", clientList.join(","));
  publishFocus();
}

std::string Server::getName(const BaseClientProxy *client) const
{
  std::string name = m_config->getCanonicalName(client->getName());
  if (name.empty()) {
    name = client->getName();
  }
  return name;
}

uint32_t Server::getActivePrimarySides() const
{
  using enum DirectionMask;
  using enum Direction;
  uint32_t sides = 0;
  if (!isLockedToComputerServer()) {
    if (hasAnyNeighbor(m_primaryClient, Left)) {
      sides |= static_cast<int>(LeftMask);
    }
    if (hasAnyNeighbor(m_primaryClient, Right)) {
      sides |= static_cast<int>(RightMask);
    }
    if (hasAnyNeighbor(m_primaryClient, Top)) {
      sides |= static_cast<int>(TopMask);
    }
    if (hasAnyNeighbor(m_primaryClient, Bottom)) {
      sides |= static_cast<int>(BottomMask);
    }
  }
  return sides;
}

bool Server::isLockedToComputerServer() const
{
  // locked if scroll-lock is toggled on
  return m_lockedToComputer;
}

bool Server::isLockedToComputer() const
{
  // locked if we say we're locked
  if (isLockedToComputerServer()) {
    if (!m_defaultLockToComputerState) {
      LOG_INFO("cursor is locked to computer, check scroll lock key");
    }
    return true;
  }

  // locked if primary says we're locked
  if (!m_disableLockToComputer && m_primaryClient->isLockedToComputer()) {
    return true;
  }

  // not locked
  return false;
}

int32_t Server::getJumpZoneSize(const BaseClientProxy *client) const
{
  if (client == m_primaryClient) {
    return m_primaryClient->getJumpZoneSize();
  } else {
    return 0;
  }
}

void Server::switchComputer(BaseClientProxy *dst, int32_t x, int32_t y, bool forScreensaver, Direction crossing)
{
  assert(dst != nullptr);

  int32_t dx;
  int32_t dy;
  int32_t dw;
  int32_t dh;
  dst->getShape(dx, dy, dw, dh);

  // any of these conditions seem to trigger when the portal permission dialog
  // is visible on wayland. this was previously an assert, but that's pretty
  // annoying since it makes the mouse unusable on the server and you'll have to
  // ssh into your machine to kill it. better to just log a warning.
  if (x < dx) {
    LOG_WARN(
        "on switch, x (%d) is less than the left boundary dx (%d)", //
        x, dx
    );
  }
  if (y < dy) {
    LOG_WARN(
        "on switch, y (%d) is less than the top boundary dy (%d)", //
        y, dy
    );
  }
  if (x >= dx + dw) {
    LOG_WARN(
        "on switch, x (%d) exceeds the right boundary (dx + width = %d)", //
        x, dx + dw
    );
  }
  if (y >= dy + dh) {
    LOG_WARN(
        "on switch, y (%d) exceeds the bottom boundary (dy + height = %d)", //
        y, dy + dh
    );
  }

  assert(m_active != nullptr);

  LOG_INFO("switch from \"%s\" to \"%s\" at %d,%d", getName(m_active).c_str(), getName(dst).c_str(), x, y);

  // stop waiting to switch
  stopSwitch();

  // record new position
  m_x = x;
  m_y = y;
  m_xDelta = 0;
  m_yDelta = 0;
  m_xDelta2 = 0;
  m_yDelta2 = 0;

  // wrapping means leaving the active computer and entering it again.
  // since that's a waste of time we skip that and just warp the
  // mouse.
  if (m_active != dst) {
    // leave active computer
    if (!m_active->leave()) {
      // cannot leave computer
      LOG_WARN("can't leave computer");
      return;
    }

    // update the primary client's clipboards if we're leaving the
    // primary computer.
    if (m_active == m_primaryClient && m_enableClipboard) {
      for (ClipboardID id = 0; id < kClipboardEnd; ++id) {
        const ClipboardInfo &clipboard = m_clipboards[id];
        if (clipboard.m_clipboardOwner == getName(m_primaryClient)) {
          onClipboardChanged(m_primaryClient, id, clipboard.m_clipboardSeqNum);
        }
      }
    }

#if defined(__APPLE__)
    if (dst != m_primaryClient) {
      std::string secureInputApplication = m_primaryClient->getSecureInputApp();
      if (secureInputApplication != "") {
        // display notification on the server
        m_primaryClient->secureInputNotification(secureInputApplication);
        // display notification on the client
        dst->secureInputNotification(secureInputApplication);
      }
    }
#endif

    // cut over
    finishSelector(false);
    auto *source = m_active;
    // Release the old target before carrying held modifiers into the new one.
    std::vector<std::pair<BaseClientProxy *, deskonnect::input::Input>> modifiers;
    for (const auto &[owner, held] : m_heldInputs) {
      if (held.target == source && held.input.kind == deskonnect::input::KeyDown &&
          ((held.input.x >= kKeyShift_L && held.input.x <= kKeyHyper_R &&
            held.input.x != kKeyCapsLock && held.input.x != kKeyShiftLock) || held.input.x == kKeyAltGr))
        modifiers.emplace_back(std::get<0>(owner), held.input);
    }
    releaseInputs(nullptr, source);
    m_active = dst;
    publishFocus();

    // increment enter sequence number
    ++m_seqNum;

    // enter new computer
    m_active->enter(x, y, m_seqNum, m_primaryClient->getToggleMask(), forScreensaver);
    for (auto &[owner, input] : modifiers) routeInput(owner, input);
    if (crossing != Direction::NoDirection) {
      const char *edge = crossing == Direction::Left ? "right" : crossing == Direction::Right ? "left" :
                         crossing == Direction::Top ? "bottom" : "top";
      const char *exitEdge = crossing == Direction::Left ? "left" : crossing == Direction::Right ? "right" :
                             crossing == Direction::Top ? "top" : "bottom";
      publishFeedback(source, {{"kind", "crossing"}, {"phase", "out"}, {"edge", exitEdge}, {"x", m_exitX}, {"y", m_exitY}});
      publishFeedback(dst, {{"kind", "crossing"}, {"phase", "in"}, {"edge", edge}, {"x", x}, {"y", y}});
    }

    if (m_enableClipboard) {
      // send the clipboard data to new active computer
      for (ClipboardID id = 0; id < kClipboardEnd; ++id) {
        // Hackity hackity hack
        if (m_clipboards[id].m_clipboard.marshall().size() > (m_maximumClipboardSize * 1024)) {
          continue;
        }
        m_active->setClipboard(id, &m_clipboards[id].m_clipboard);
      }
    }

    auto *info = new Server::SwitchToComputerInfo(m_active->getName());
    m_events->addEvent(Event(EventTypes::ServerComputerSwitched, this, info));
  } else {
    m_active->mouseMove(x, y);
  }
}

void Server::jumpToComputer(BaseClientProxy *newComputer)
{
  assert(newComputer != nullptr);

  // record the current cursor position on the active computer
  m_active->setJumpCursorPos(m_x, m_y);

  // get the last cursor position on the target computer
  int32_t x;
  int32_t y;
  newComputer->getJumpCursorPos(x, y);

  switchComputer(newComputer, x, y, false);
}

float Server::mapToFraction(const BaseClientProxy *client, Direction dir, int32_t x, int32_t y) const
{
  int32_t sx;
  int32_t sy;
  int32_t sw;
  int32_t sh;
  client->getShape(sx, sy, sw, sh);
  switch (dir) {
    using enum Direction;
  case Left:
  case Right:
    return (y - sy + 0.5f) / static_cast<float>(sh);

  case Top:
  case Bottom:
    return (x - sx + 0.5f) / static_cast<float>(sw);

  case NoDirection:
    assert(0 && "bad direction");
    break;
  }
  return 0.0f;
}

void Server::mapToPixel(const BaseClientProxy *client, Direction dir, float f, int32_t &x, int32_t &y) const
{
  int32_t sx;
  int32_t sy;
  int32_t sw;
  int32_t sh;
  client->getShape(sx, sy, sw, sh);
  switch (dir) {
    using enum Direction;
  case Left:
  case Right:
    y = static_cast<int32_t>(f * sh) + sy;
    break;

  case Top:
  case Bottom:
    x = static_cast<int32_t>(f * sw) + sx;
    break;

  case NoDirection:
    assert(0 && "bad direction");
    break;
  }
}

bool Server::hasAnyNeighbor(const BaseClientProxy *client, Direction dir) const
{
  assert(client != nullptr);

  return m_config->hasNeighbor(getName(client), dir);
}

BaseClientProxy *Server::getNeighbor(const BaseClientProxy *src, Direction dir, int32_t &x, int32_t &y) const
{
  // note -- must be locked on entry

  assert(src != nullptr);

  // get source computer name
  std::string srcName = getName(src);
  assert(!srcName.empty());
  LOG_VERBOSE("find neighbor on %s of \"%s\"", Config::dirName(dir), srcName.c_str());

  // convert position to fraction
  float t = mapToFraction(src, dir, x, y);

  // search for the closest neighbor that exists in direction dir
  float tTmp;
  for (;;) {
    std::string dstName(m_config->getNeighbor(srcName, dir, t, &tTmp));

    // if nothing in that direction then return nullptr. if the
    // destination is the source then we can make no more
    // progress in this direction.  since we haven't found a
    // connected neighbor we return nullptr.
    if (dstName.empty()) {
      LOG_VERBOSE("no neighbor on %s of \"%s\"", Config::dirName(dir), srcName.c_str());
      return nullptr;
    }

    // look up neighbor cell.  if the computer is connected and
    // ready then we can stop.
    if (ClientList::const_iterator index = m_clients.find(dstName); index != m_clients.end()) {
      LOG_VERBOSE("\"%s\" is on %s of \"%s\" at %f", dstName.c_str(), Config::dirName(dir), srcName.c_str(), t);
      mapToPixel(index->second, dir, tTmp, x, y);
      return index->second;
    }

    // skip over unconnected computer
    LOG_VERBOSE("ignored \"%s\" on %s of \"%s\"", dstName.c_str(), Config::dirName(dir), srcName.c_str());
    srcName = dstName;

    // use position on skipped computer
    t = tTmp;
  }
}

BaseClientProxy *Server::mapToNeighbor(BaseClientProxy *src, Direction srcSide, int32_t &x, int32_t &y) const
{
  // note -- must be locked on entry

  assert(src != nullptr);

  // get the first neighbor
  BaseClientProxy *dst = getNeighbor(src, srcSide, x, y);
  if (dst == nullptr) {
    return nullptr;
  }

  // get the source computer's size
  int32_t dx;
  int32_t dy;
  int32_t dw;
  int32_t dh;
  BaseClientProxy *lastGoodComputer = src;
  lastGoodComputer->getShape(dx, dy, dw, dh);

  // find destination computer, adjusting x or y (but not both).  the
  // searches are done in a sort of canonical computer space where
  // the upper-left corner is 0,0 for each computer.  we adjust from
  // actual to canonical position on entry to and from canonical to
  // actual on exit from the search.
  switch (srcSide) {
    using enum Direction;
  case Left:
    x -= dx;
    while (dst != nullptr) {
      lastGoodComputer = dst;
      lastGoodComputer->getShape(dx, dy, dw, dh);
      x += dw;
      if (x >= 0) {
        break;
      }
      LOG_VERBOSE("skipping over computer %s", getName(dst).c_str());
      dst = getNeighbor(lastGoodComputer, srcSide, x, y);
    }
    assert(lastGoodComputer != nullptr);
    x += dx;
    break;

  case Right:
    x -= dx;
    while (dst != nullptr) {
      x -= dw;
      lastGoodComputer = dst;
      lastGoodComputer->getShape(dx, dy, dw, dh);
      if (x < dw) {
        break;
      }
      LOG_VERBOSE("skipping over computer %s", getName(dst).c_str());
      dst = getNeighbor(lastGoodComputer, srcSide, x, y);
    }
    assert(lastGoodComputer != nullptr);
    x += dx;
    break;

  case Top:
    y -= dy;
    while (dst != nullptr) {
      lastGoodComputer = dst;
      lastGoodComputer->getShape(dx, dy, dw, dh);
      y += dh;
      if (y >= 0) {
        break;
      }
      LOG_VERBOSE("skipping over computer %s", getName(dst).c_str());
      dst = getNeighbor(lastGoodComputer, srcSide, x, y);
    }
    assert(lastGoodComputer != nullptr);
    y += dy;
    break;

  case Bottom:
    y -= dy;
    while (dst != nullptr) {
      y -= dh;
      lastGoodComputer = dst;
      lastGoodComputer->getShape(dx, dy, dw, dh);
      if (y < dh) {
        break;
      }
      LOG_VERBOSE("skipping over computer %s", getName(dst).c_str());
      dst = getNeighbor(lastGoodComputer, srcSide, x, y);
    }
    assert(lastGoodComputer != nullptr);
    y += dy;
    break;

  case NoDirection:
    assert(0 && "bad direction");
    return nullptr;
  }

  // save destination computer
  assert(lastGoodComputer != nullptr);
  dst = lastGoodComputer;

  // if entering primary computer then be sure to move in far enough
  // to avoid the jump zone.  if entering a side that doesn't have
  // a neighbor (i.e. an asymmetrical side) then we don't need to
  // move inwards because that side can't provoke a jump.
  avoidJumpZone(dst, srcSide, x, y);

  return dst;
}

void Server::avoidJumpZone(const BaseClientProxy *dst, Direction dir, int32_t &x, int32_t &y) const
{
  // we only need to avoid jump zones on the primary computer
  if (dst != m_primaryClient) {
    return;
  }

  const std::string dstName(getName(dst));
  int32_t dx;
  int32_t dy;
  int32_t dw;
  int32_t dh;
  dst->getShape(dx, dy, dw, dh);
  float t = mapToFraction(dst, dir, x, y);
  int32_t z = getJumpZoneSize(dst);

  // move in far enough to avoid the jump zone.  if entering a side
  // that doesn't have a neighbor (i.e. an asymmetrical side) then we
  // don't need to move inwards because that side can't provoke a jump.
  switch (dir) {
    using enum Direction;
  case Left:
    if (!m_config->getNeighbor(dstName, Right, t, nullptr).empty() && x > dx + dw - 1 - z)
      x = dx + dw - 1 - z;
    break;

  case Right:
    if (!m_config->getNeighbor(dstName, Left, t, nullptr).empty() && x < dx + z)
      x = dx + z;
    break;

  case Top:
    if (!m_config->getNeighbor(dstName, Bottom, t, nullptr).empty() && y > dy + dh - 1 - z)
      y = dy + dh - 1 - z;
    break;

  case Bottom:
    if (!m_config->getNeighbor(dstName, Top, t, nullptr).empty() && y < dy + z)
      y = dy + z;
    break;

  case NoDirection:
    assert(0 && "bad direction");
  }
}

bool Server::isSwitchOkay(
    BaseClientProxy *newComputer, Direction dir, int32_t x, int32_t y, int32_t xActive, int32_t yActive
)
{
  LOG_VERBOSE("try to leave \"%s\" on %s", getName(m_active).c_str(), Config::dirName(dir));

  // is there a neighbor?
  if (newComputer == nullptr) {
    // there's no neighbor.  we don't want to switch and we don't
    // want to try to switch later.
    LOG_VERBOSE("no neighbor %s", Config::dirName(dir));
    stopSwitch();
    return false;
  }

  // should we switch or not?
  bool preventSwitch = false;
  bool allowSwitch = false;

  // note if the switch direction has changed.  save the new
  // direction and computer if so.
  m_exitX = xActive;
  m_exitY = yActive;
  bool isNewDirection = (dir != m_switchDir);
  if (isNewDirection || m_switchComputer == nullptr) {
    m_switchDir = dir;
    m_switchComputer = newComputer;
  }

  // is this a double tap and do we care?
  if (!allowSwitch && m_switchTwoTapDelay > 0.0) {
    if (isNewDirection || !isSwitchTwoTapStarted() || !shouldSwitchTwoTap()) {
      // tapping a different or new edge or second tap not
      // fast enough.  prepare for second tap.
      preventSwitch = true;
      startSwitchTwoTap();
    } else {
      // got second tap
      allowSwitch = true;
    }
  }

  // if waiting before a switch then prepare to switch later
  if (!allowSwitch && m_switchWaitDelay > 0.0) {
    if (isNewDirection || !isSwitchWaitStarted()) {
      startSwitchWait(x, y);
    }
    preventSwitch = true;
  }

  // are we in a locked corner?  first check if computer has the option set
  // and, if not, check the global options.
  const Config::ScreenOptions *options = m_config->getOptions(getName(m_active));
  if (options == nullptr || !options->contains(kOptionComputerSwitchCorners)) {
    options = m_config->getOptions("");
  }
  if (options != nullptr && options->contains(kOptionComputerSwitchCorners)) {
    // get corner mask and size
    Config::ScreenOptions::const_iterator i = options->find(kOptionComputerSwitchCorners);
    auto corners = static_cast<uint32_t>(i->second);
    i = options->find(kOptionComputerSwitchCornerSize);
    int32_t size = 0;
    if (i != options->end()) {
      size = i->second;
    }
    // see if we're in a locked corner
    if ((getCorner(m_active, xActive, yActive, size) & corners) != 0) {
      // yep, no switching
      LOG_VERBOSE("locked in corner");
      preventSwitch = true;
      stopSwitch();
    }
  }

  // ignore if mouse is locked to computer and don't try to switch later
  if (!preventSwitch && isLockedToComputer()) {
    LOG_VERBOSE("locked to computer");
    preventSwitch = true;
    stopSwitch();
  }

  return !preventSwitch;
}

void Server::noSwitch(int32_t x, int32_t y)
{
  armSwitchTwoTap(x, y);
  stopSwitchWait();
}

void Server::stopSwitch()
{
  if (m_switchComputer != nullptr) {
    m_switchComputer = nullptr;
    m_switchDir = Direction::NoDirection;
    stopSwitchTwoTap();
    stopSwitchWait();
  }
}

void Server::startSwitchTwoTap()
{
  m_switchTwoTapEngaged = true;
  m_switchTwoTapArmed = false;
  m_switchTwoTapTimer.reset();
  LOG_VERBOSE("waiting for second tap");
}

void Server::armSwitchTwoTap(int32_t x, int32_t y)
{
  if (m_switchTwoTapEngaged) {
    if (m_switchTwoTapTimer.getTime() > m_switchTwoTapDelay) {
      // second tap took too long.  disengage.
      stopSwitchTwoTap();
    } else if (!m_switchTwoTapArmed) {
      // still time for a double tap.  see if we left the tap
      // zone and, if so, arm the two tap.
      int32_t ax;
      int32_t ay;
      int32_t aw;
      int32_t ah;
      m_active->getShape(ax, ay, aw, ah);
      int32_t tapZone = m_primaryClient->getJumpZoneSize();
      if (tapZone < m_switchTwoTapZone) {
        tapZone = m_switchTwoTapZone;
      }
      if (x >= ax + tapZone && x < ax + aw - tapZone && y >= ay + tapZone && y < ay + ah - tapZone) {
        // win32 can generate bogus mouse events that appear to
        // move in the opposite direction that the mouse actually
        // moved.  try to ignore that crap here.
        switch (m_switchDir) {
          using enum Direction;
        case Left:
          m_switchTwoTapArmed = (m_xDelta > 0 && m_xDelta2 > 0);
          break;

        case Right:
          m_switchTwoTapArmed = (m_xDelta < 0 && m_xDelta2 < 0);
          break;

        case Top:
          m_switchTwoTapArmed = (m_yDelta > 0 && m_yDelta2 > 0);
          break;

        case Bottom:
          m_switchTwoTapArmed = (m_yDelta < 0 && m_yDelta2 < 0);
          break;

        default:
          break;
        }
      }
    }
  }
}

void Server::stopSwitchTwoTap()
{
  m_switchTwoTapEngaged = false;
  m_switchTwoTapArmed = false;
}

bool Server::isSwitchTwoTapStarted() const
{
  return m_switchTwoTapEngaged;
}

bool Server::shouldSwitchTwoTap() const
{
  // this is the second tap if two-tap is armed and this tap
  // came fast enough
  return (m_switchTwoTapArmed && m_switchTwoTapTimer.getTime() <= m_switchTwoTapDelay);
}

void Server::startSwitchWait(int32_t x, int32_t y)
{
  stopSwitchWait();
  m_switchWaitX = x;
  m_switchWaitY = y;
  m_switchWaitTimer = m_events->newOneShotTimer(m_switchWaitDelay, this);
  LOG_VERBOSE("waiting to switch");
}

void Server::stopSwitchWait()
{
  if (m_switchWaitTimer != nullptr) {
    m_events->deleteTimer(m_switchWaitTimer);
    m_switchWaitTimer = nullptr;
  }
}

bool Server::isSwitchWaitStarted() const
{
  return (m_switchWaitTimer != nullptr);
}

uint32_t Server::getCorner(const BaseClientProxy *client, int32_t x, int32_t y, int32_t size) const
{
  assert(client != nullptr);

  // get client computer shape
  int32_t ax;
  int32_t ay;
  int32_t aw;
  int32_t ah;
  client->getShape(ax, ay, aw, ah);

  // check for x,y on the left or right
  int32_t xSide;
  if (x <= ax) {
    xSide = -1;
  } else if (x >= ax + aw - 1) {
    xSide = 1;
  } else {
    xSide = 0;
  }

  // check for x,y on the top or bottom
  int32_t ySide;
  if (y <= ay) {
    ySide = -1;
  } else if (y >= ay + ah - 1) {
    ySide = 1;
  } else {
    ySide = 0;
  }

  // if against the left or right then check if y is within size
  if (xSide != 0) {
    if (y < ay + size) {
      return (xSide < 0) ? s_topLeftCornerMask : s_topRightCornerMask;
    } else if (y >= ay + ah - size) {
      return (xSide < 0) ? s_bottomLeftCornerMask : s_bottomRightCornerMask;
    }
  }

  // if against the left or right then check if y is within size
  if (ySide != 0) {
    if (x < ax + size) {
      return (ySide < 0) ? s_topLeftCornerMask : s_bottomLeftCornerMask;
    } else if (x >= ax + aw - size) {
      return (ySide < 0) ? s_topRightCornerMask : s_bottomRightCornerMask;
    }
  }

  return s_noCornerMask;
}

void Server::stopRelativeMoves()
{
  if (m_relativeMoves && m_active != m_primaryClient) {
    // warp to the center of the active client so we know where we are
    int32_t ax;
    int32_t ay;
    int32_t aw;
    int32_t ah;
    m_active->getShape(ax, ay, aw, ah);
    m_x = ax + (aw >> 1);
    m_y = ay + (ah >> 1);
    m_xDelta = 0;
    m_yDelta = 0;
    m_xDelta2 = 0;
    m_yDelta2 = 0;
    LOG_VERBOSE("synchronize move on %s by %d,%d", getName(m_active).c_str(), m_x, m_y);
    m_active->mouseMove(m_x, m_y);
  }
}

void Server::sendOptions(BaseClientProxy *client) const
{
  OptionsList optionsList;

  // look up options for client
  const Config::ScreenOptions *options = m_config->getOptions(getName(client));
  if (options != nullptr) {
    // convert options to a more convenient form for sending
    optionsList.reserve(2 * options->size());
    for (auto [optionId, optionValue] : *options) {
      optionsList.push_back(optionId);
      optionsList.push_back(static_cast<uint32_t>(optionValue));
    }
  }

  // look up global options
  options = m_config->getOptions("");
  if (options != nullptr) {
    // convert options to a more convenient form for sending
    optionsList.reserve(optionsList.size() + 2 * options->size());
    for (auto [optionId, optionValue] : *options) {
      optionsList.push_back(optionId);
      optionsList.push_back(static_cast<uint32_t>(optionValue));
    }
  }

  if (auto *peer = dynamic_cast<ClientProxy1_0 *>(client); peer && m_clientListener) {
    // Advertise only after admission. Deskflow ignores unknown option/value pairs.
    peer->offerLayout(getName(client), m_clientListener->securityLevel() == SecurityLevel::PeerAuth);
    optionsList.push_back(deskonnect::layout::capability);
    optionsList.push_back(1);
  }
  // send the options
  client->resetOptions();
  client->setOptions(optionsList);
}

void Server::processOptions()
{
  const Config::ScreenOptions *options = m_config->getOptions("");
  if (options == nullptr) {
    return;
  }

  bool newRelativeMoves = m_relativeMoves;
  for (auto [optionId, optionValue] : *options) {
    const OptionID id = optionId;
    const OptionValue value = optionValue;
    if (id == kOptionComputerSwitchDelay) {
      m_switchWaitDelay = 1.0e-3 * static_cast<double>(value);
      if (m_switchWaitDelay < 0.0) {
        m_switchWaitDelay = 0.0;
      }
      stopSwitchWait();
    } else if (id == kOptionComputerSwitchTwoTap) {
      m_switchTwoTapDelay = 1.0e-3 * static_cast<double>(value);
      if (m_switchTwoTapDelay < 0.0) {
        m_switchTwoTapDelay = 0.0;
      }
      stopSwitchTwoTap();
    } else if (id == kOptionRelativeMouseMoves) {
      newRelativeMoves = (value != 0);
    } else if (id == kOptionDefaultLockToComputerState) {
      m_defaultLockToComputerState = (value != 0);
    } else if (id == kOptionDisableLockToComputer) {
      m_disableLockToComputer = (value != 0);
    } else if (id == kOptionClipboardSharing) {
      m_enableClipboard = value;
      if (!m_enableClipboard) {
        LOG_INFO("clipboard sharing is disabled");
      }
    } else if (id == kOptionClipboardSharingSize) {
      if (value <= 0) {
        m_maximumClipboardSize = 0;
        LOG_INFO(
            "clipboard sharing is disabled because the "
            "maximum shared clipboard size is set to 0"
        );
      } else {
        m_maximumClipboardSize = static_cast<size_t>(value);
      }
    }
  }
  if (m_relativeMoves && !newRelativeMoves) {
    stopRelativeMoves();
  }
  m_relativeMoves = newRelativeMoves;
  m_protocol = Settings::networkProtocol();
}

void Server::handleShapeChanged(BaseClientProxy *client)
{
  if (!m_clientSet.contains(client)) {
    return;
  }

  LOG_DEBUG("computer \"%s\" shape changed", getName(client).c_str());

  // update jump coordinate
  int32_t x;
  int32_t y;
  client->getCursorPos(x, y);
  client->setJumpCursorPos(x, y);

  // update the mouse coordinates
  if (client == m_active) {
    m_x = x;
    m_y = y;
  }

  // handle resolution change to primary computer
  if (client == m_primaryClient) {
    if (client == m_active) {
      onMouseMovePrimary(m_x, m_y);
    } else {
      onMouseMoveSecondary(0, 0);
    }
  }
}

void Server::handleClipboardGrabbed(const Event &event, BaseClientProxy *grabber)
{
  if (!m_enableClipboard || (m_maximumClipboardSize == 0)) {
    return;
  }

  // ignore events from unknown clients
  if (!m_clientSet.contains(grabber)) {
    return;
  }
  const auto *info = static_cast<const IComputer::ClipboardInfo *>(event.getData());

  // ignore grab if sequence number is old.  always allow primary
  // computer to grab.
  ClipboardInfo &clipboard = m_clipboards[info->m_id];
  if (grabber != m_primaryClient && info->m_sequenceNumber < clipboard.m_clipboardSeqNum) {
    LOG_DEBUG("ignored computer \"%s\" grab of clipboard %d", getName(grabber).c_str(), info->m_id);
    return;
  }

  // mark computer as owning clipboard
  LOG_DEBUG(
      "computer \"%s\" grabbed clipboard %d from \"%s\"", getName(grabber).c_str(), info->m_id,
      clipboard.m_clipboardOwner.c_str()
  );
  clipboard.m_clipboardOwner = getName(grabber);
  clipboard.m_clipboardSeqNum = info->m_sequenceNumber;

  // clear the clipboard data (since it's not known at this point)
  if (clipboard.m_clipboard.open(0)) {
    clipboard.m_clipboard.empty();
    clipboard.m_clipboard.close();
  }
  clipboard.m_clipboardData = clipboard.m_clipboard.marshall();

  // tell all other computers to take ownership of clipboard.  tell the
  // grabber that it's clipboard isn't dirty.
  for (auto index = m_clients.begin(); index != m_clients.end(); ++index) {
    BaseClientProxy *client = index->second;
    if (client == grabber) {
      client->setClipboardDirty(info->m_id, false);
    } else {
      client->grabClipboard(info->m_id);
    }
  }

  if (grabber == m_primaryClient && m_active != m_primaryClient) {
    LOG_DEBUG("clipboard grabbed while active computer was changed, resending clipboard data");
    onClipboardChanged(m_primaryClient, info->m_id, clipboard.m_clipboardSeqNum);
  }
}

void Server::handleClipboardChanged(const Event &event, BaseClientProxy *client)
{
  // ignore events from unknown clients
  if (!m_clientSet.contains(client)) {
    return;
  }
  const auto *info = static_cast<const IComputer::ClipboardInfo *>(event.getData());
  onClipboardChanged(client, info->m_id, info->m_sequenceNumber);
}

void Server::handleKeyDownEvent(const Event &event)
{
  if (!(deskonnect::input::localDevices.load() & deskonnect::input::Keyboard)) return;
  const auto *info = static_cast<IPlatformComputer::KeyInfo *>(event.getData());
  if (m_selectorTimer && m_selectedComputer.empty() &&
      !(info->m_key >= kKeyShift_L && info->m_key <= kKeyHyper_R)) finishSelector(false);
  if (!info->mayRelay(m_keyboardBroadcasting)) return;
  auto lang = AppUtil::instance().getCurrentLanguageCode();
  onKeyDown(info->m_key, info->m_mask, info->m_button, lang, info->m_computers.c_str());
}

void Server::handleKeyUpEvent(const Event &event)
{
  if (!(deskonnect::input::localDevices.load() & deskonnect::input::Keyboard)) return;
  auto *info = static_cast<IPlatformComputer::KeyInfo *>(event.getData());
  if (!info->mayRelay(m_keyboardBroadcasting)) {
    // A held modifier may have been carried back to the primary on enter.
    auto held = m_heldInputs.find({m_primaryClient, true, info->m_button});
    if (held == m_heldInputs.end() || held->second.target != m_primaryClient) return;
  }
  onKeyUp(info->m_key, info->m_mask, info->m_button, info->m_computers.c_str());
}

void Server::handleKeyRepeatEvent(const Event &event)
{
  if (!(deskonnect::input::localDevices.load() & deskonnect::input::Keyboard)) return;
  const auto *info = static_cast<IPlatformComputer::KeyInfo *>(event.getData());
  if (!info->mayRelay(m_keyboardBroadcasting)) return;
  auto lang = AppUtil::instance().getCurrentLanguageCode();
  onKeyRepeat(info->m_key, info->m_mask, info->m_count, info->m_button, lang);
}

void Server::handleButtonDownEvent(const Event &event)
{
  if (!(deskonnect::input::localDevices.load() & deskonnect::input::Mouse)) return;
  const auto *info = static_cast<IPlatformComputer::ButtonInfo *>(event.getData());
  onMouseDown(info->m_button);
}

void Server::handleButtonUpEvent(const Event &event)
{
  if (!(deskonnect::input::localDevices.load() & deskonnect::input::Mouse)) return;
  const auto *info = static_cast<IPlatformComputer::ButtonInfo *>(event.getData());
  onMouseUp(info->m_button);
}

void Server::handleMotionPrimaryEvent(const Event &event)
{
  if (!(deskonnect::input::localDevices.load() & deskonnect::input::Mouse)) return;
  const auto *info = static_cast<IPlatformComputer::MotionInfo *>(event.getData());
  onMouseMovePrimary(info->m_x, info->m_y);
}

void Server::handleMotionSecondaryEvent(const Event &event)
{
  if (!(deskonnect::input::localDevices.load() & deskonnect::input::Mouse)) return;
  const auto *info = static_cast<IPlatformComputer::MotionInfo *>(event.getData());
  onMouseMoveSecondary(info->m_x, info->m_y);
}

void Server::handleWheelEvent(const Event &event)
{
  if (!(deskonnect::input::localDevices.load() & deskonnect::input::Mouse)) return;
  const auto *info = static_cast<IPlatformComputer::WheelInfo *>(event.getData());
  onMouseWheel(info->m_xDelta, info->m_yDelta);
}

void Server::handleSwitchWaitTimeout()
{
  // ignore if mouse is locked to computer
  if (isLockedToComputer()) {
    LOG_VERBOSE("locked to computer");
    stopSwitch();
    return;
  }

  // switch computer
  switchComputer(m_switchComputer, m_switchWaitX, m_switchWaitY, false, m_switchDir);
}

void Server::handleClientDisconnected(BaseClientProxy *client)
{
  // client has disconnected.  it might be an old client or an
  // active client.  we don't care so just handle it both ways.
  if (auto *peer = dynamic_cast<ClientProxy1_0 *>(client))
    ipcSendToClient("layoutPeerLeft", deskonnect::layout::encode({{"session", peer->layoutSession()}}));
  removeActiveClient(client);
  removeOldClient(client);

  // m_clients always contains the primary (server) computer, so 1 means no remote clients.
  using enum deskflow::core::ConnectionState;
  ipcSendConnectionState(m_clients.size() <= 1 ? Listening : Connected);
  sendConnectedClientsIpc();

  delete client;
}

void Server::handleClientCloseTimeout(BaseClientProxy *client)
{
  // client took too long to disconnect.  just dump it.
  LOG_INFO("forced disconnection of client \"%s\"", getName(client).c_str());
  removeOldClient(client);

  delete client;
}

void Server::handleSwitchToComputerEvent(const Event &event)
{
  const auto *info = static_cast<SwitchToComputerInfo *>(event.getData());

  ClientList::const_iterator index = m_clients.find(info->m_computer);
  if (index == m_clients.end()) {
    LOG_VERBOSE("computer \"%s\" not active", info->m_computer.c_str());
  } else {
    jumpToComputer(index->second);
  }
}

void Server::handleSwitchInDirectionEvent(const Event &event)
{
  const auto *info = static_cast<SwitchInDirectionInfo *>(event.getData());

  // jump to computer in chosen direction from center of this computer
  int32_t x = m_x;
  int32_t y = m_y;
  BaseClientProxy *newComputer = getNeighbor(m_active, info->m_direction, x, y);
  if (newComputer == nullptr) {
    LOG_VERBOSE("no neighbor %s", Config::dirName(info->m_direction));
  } else {
    jumpToComputer(newComputer);
  }
}

std::vector<std::string> Server::navigationOrder() const
{
  std::vector<std::string> order;
  const auto screens = deskonnect::layout::snapshot().value("screens").toArray();
  for (const auto &item : screens) {
    auto name = item.toObject().value("name").toString().toStdString();
    if (m_clients.contains(name) && std::ranges::find(order, name) == order.end()) order.push_back(name);
  }
  for (const auto &[name, client] : m_clients)
    if (std::ranges::find(order, name) == order.end()) order.push_back(name);
  return order;
}

void Server::publishFocus() const
{
  QJsonObject connectedNumbers;
  for (const auto &[name, client] : m_clients) {
    const auto computer = QString::fromStdString(name);
    connectedNumbers.insert(computer, m_screenNumbers.value(computer).toInt());
  }
  ipcSendToClient("deskFocus", deskonnect::layout::encode({
    {"computer", QString::fromStdString(getName(m_active))}, {"locked", m_lockedToComputer},
    {"numbers", connectedNumbers}
  }));
}

void Server::publishFeedback(BaseClientProxy *target, const QJsonObject &state)
{
  if (target == m_primaryClient)
    ipcSendToClient("screenFeedback", deskonnect::layout::encode(state));
  else if (auto *peer = dynamic_cast<ClientProxy1_0 *>(target))
    peer->sendFeedback(state);
}

void Server::publishSelector(bool visible)
{
  QJsonArray choices;
  if (visible) {
    for (const auto &name : navigationOrder()) {
      const auto text = QString::fromStdString(name);
      choices.append(QJsonObject{{"name",text},{"number",m_screenNumbers.value(text).toInt()}});
    }
  }
  QJsonObject state{{"visible",visible},{"choices",choices},{"selected",QString::fromStdString(m_selectedComputer)}};
  if (m_active == m_primaryClient)
    ipcSendToClient("screenSelector", deskonnect::layout::encode(state));
  else if (auto *peer = dynamic_cast<ClientProxy1_0 *>(m_active))
    peer->sendSelector(state);
}

void Server::armSelector(KeyModifierMask mask)
{
  if (m_selectorTimer || !m_selectedComputer.empty() || m_clients.size() < 2) return;
  const KeyID keys[] = {kKeyLeft, kKeyRight, kKeyUp, kKeyDown, kKeyEscape,
                        '1', '2', '3', '4', '5', '6', '7', '8', '9'};
  for (KeyID key : keys) {
    const auto id = m_primaryClient->registerHotKey(key, mask);
    if (id) m_selectorKeys.emplace(id, key);
  }
  m_selectorTimer = m_events->newOneShotTimer(0.24, nullptr);
  m_events->addHandler(EventTypes::Timer, m_selectorTimer, [this](const Event &) {
    if (m_selectedComputer.empty()) m_selectedComputer = getName(m_active);
    publishSelector(true);
  });
}

void Server::finishSelector(bool commit)
{
  if (!m_selectorTimer) return;
  m_events->removeHandler(EventTypes::Timer, m_selectorTimer);
  m_events->deleteTimer(m_selectorTimer);
  m_selectorTimer = nullptr;
  for (const auto &[id,key] : m_selectorKeys) m_primaryClient->unregisterHotKey(id);
  m_selectorKeys.clear();
  if (m_selectedComputer.empty()) return;
  publishSelector(false);
  const auto name = std::exchange(m_selectedComputer, {});
  if (commit && m_clients.contains(name) && m_clients.at(name) != m_active) jumpToComputer(m_clients.at(name));
}

void Server::navigateSelector(KeyID key)
{
  if (key == kKeyEscape) { finishSelector(false); return; }
  const auto order = navigationOrder();
  if (key >= '1' && key <= '9') {
    for (const auto &name : order) {
      if (m_screenNumbers.value(QString::fromStdString(name)).toInt() == int(key - '0')) {
        m_selectedComputer = name;
        finishSelector(true);
        return;
      }
    }
    return;
  }
  if (m_selectedComputer.empty()) m_selectedComputer = getName(m_active);
  const auto current = std::ranges::find(order, m_selectedComputer);
  if (current == order.end()) { finishSelector(false); return; }
  const auto index = std::distance(order.begin(), current);
  const auto step = key == kKeyLeft || key == kKeyUp ? -1 : 1;
  m_selectedComputer = order[(index + order.size() + step) % order.size()];
  publishSelector(true);
}

void Server::handleToggleComputerEvent(const Event &)
{
  const auto computers = navigationOrder();

  if (computers.size() < 2) {
    LOG_ERR("not enough computers to toggle");
    return;
  }

  // Find the current active computer
  std::string currentComputer = getName(m_active);
  auto it = std::ranges::find(computers, currentComputer);
  if (it == computers.end()) {
    LOG_ERR("current computer not found in list");
    return;
  }

  // Find the next computer
  auto nextIt = it + 1;
  if (nextIt == computers.end()) {
    nextIt = computers.begin();
  }

  // Find the client for the next computer
  ClientList::const_iterator clientIt = m_clients.find(*nextIt);
  if (clientIt == m_clients.end()) {
    LOG_ERR("next computer not active");
    return;
  }

  jumpToComputer(clientIt->second);
  if (m_active == clientIt->second) {
    const auto name = QString::fromStdString(*nextIt);
    publishFeedback(m_active, {{"kind", "switch"}, {"name", name}, {"number", m_screenNumbers.value(name).toInt()}});
  }
}

void Server::handleKeyboardBroadcastEvent(const Event &event)
{
  const auto *info = static_cast<KeyboardBroadcastInfo *>(event.getData());

  // choose new state
  bool newState;
  switch (info->m_state) {
  default:
  case KeyboardBroadcastInfo::kOn:
    newState = true;
    break;

  case KeyboardBroadcastInfo::kOff:
    newState = false;
    break;

  case KeyboardBroadcastInfo::kToggle:
    newState = !m_keyboardBroadcasting;
    break;
  }

  // enter new state
  if (newState != m_keyboardBroadcasting || info->m_computers != m_keyboardBroadcastingComputers) {
    m_keyboardBroadcasting = newState;
    m_keyboardBroadcastingComputers = info->m_computers;
    LOG(
        (CLOG_DEBUG "keyboard broadcasting %s: %s", m_keyboardBroadcasting ? "on" : "off",
         m_keyboardBroadcastingComputers.c_str())
    );
  }
}

void Server::handleLockCursorToComputerEvent(const Event &event)
{
  const auto *info = static_cast<LockCursorToComputerInfo *>(event.getData());

  // choose new state
  bool newState;
  switch (info->m_state) {
  default:
  case LockCursorToComputerInfo::kOn:
    newState = true;
    break;

  case LockCursorToComputerInfo::kOff:
    newState = false;
    break;

  case LockCursorToComputerInfo::kToggle:
    newState = !m_lockedToComputer;
    break;
  }

  // enter new state
  if (newState != m_lockedToComputer) {
    m_lockedToComputer = newState;
    publishFeedback(m_active, {{"kind", "lock"}, {"locked", newState}});
    publishFocus();
    LOG_INFO("cursor %s current computer", m_lockedToComputer ? "locked to" : "unlocked from");

    m_primaryClient->reconfigure(getActivePrimarySides());
    if (!isLockedToComputerServer()) {
      stopRelativeMoves();
    }
  }
}

void Server::onClipboardChanged(const BaseClientProxy *sender, ClipboardID id, uint32_t seqNum)
{
  ClipboardInfo &clipboard = m_clipboards[id];

  // ignore update if sequence number is old
  if (seqNum < clipboard.m_clipboardSeqNum) {
    LOG_INFO("ignored computer \"%s\" update of clipboard %d (mis-sequenced)", getName(sender).c_str(), id);
    return;
  }

  // should be the expected client
  assert(sender == m_clients.find(clipboard.m_clipboardOwner)->second);

  // get data
  sender->getClipboard(id, &clipboard.m_clipboard);

  std::string data = clipboard.m_clipboard.marshall();
  if (data.size() > m_maximumClipboardSize * 1024) {
    LOG_WARN("not sending clipboard data, exceeds limit: %i KB", m_maximumClipboardSize);
    return;
  }

  // ignore if data hasn't changed
  if (data == clipboard.m_clipboardData) {
    LOG_DEBUG("ignored computer \"%s\" update of clipboard %d (unchanged)", clipboard.m_clipboardOwner.c_str(), id);
    return;
  }

  // got new data
  LOG_INFO("computer \"%s\" updated clipboard %d", clipboard.m_clipboardOwner.c_str(), id);
  clipboard.m_clipboardData = data;

  // tell all clients except the sender that the clipboard is dirty
  for (ClientList::const_iterator index = m_clients.begin(); index != m_clients.end(); ++index) {
    BaseClientProxy *client = index->second;
    client->setClipboardDirty(id, client != sender);
  }

  // send the new clipboard to the active computer
  m_active->setClipboard(id, &clipboard.m_clipboard);
}

void Server::onScreensaver(bool activated)
{
  LOG_DEBUG("onScreenSaver %s", activated ? "activated" : "deactivated");

  if (activated) {
    // save current computer and position
    m_activeSaver = m_active;
    m_xSaver = m_x;
    m_ySaver = m_y;

    // jump to primary computer
    if (m_active != m_primaryClient) {
      switchComputer(m_primaryClient, 0, 0, true);
    }
  } else {
    // jump back to previous computer and position.  we must check
    // that the position is still valid since the computer may have
    // changed resolutions while the computer saver was running.
    if (m_activeSaver != nullptr && m_activeSaver != m_primaryClient) {
      // check position
      BaseClientProxy *computer = m_activeSaver;
      int32_t x;
      int32_t y;
      int32_t w;
      int32_t h;
      computer->getShape(x, y, w, h);
      int32_t zoneSize = getJumpZoneSize(computer);
      if (m_xSaver < x + zoneSize) {
        m_xSaver = x + zoneSize;
      } else if (m_xSaver >= x + w - zoneSize) {
        m_xSaver = x + w - zoneSize - 1;
      }
      if (m_ySaver < y + zoneSize) {
        m_ySaver = y + zoneSize;
      } else if (m_ySaver >= y + h - zoneSize) {
        m_ySaver = y + h - zoneSize - 1;
      }

      // jump
      switchComputer(computer, m_xSaver, m_ySaver, false);
    }

    // reset state
    m_activeSaver = nullptr;
  }

  // send message to all clients
  for (ClientList::const_iterator index = m_clients.begin(); index != m_clients.end(); ++index) {
    BaseClientProxy *client = index->second;
    client->screensaver(activated);
  }
}

KeyModifierMask Server::sharedModifiers() const
{
  KeyModifierMask mask = 0;
  for (const auto &[source, held] : m_heldInputs) {
    if (held.input.kind != deskonnect::input::KeyDown) continue;
    switch (held.input.x) {
    case kKeyShift_L: case kKeyShift_R: mask |= KeyModifierShift; break;
    case kKeyControl_L: case kKeyControl_R: mask |= KeyModifierControl; break;
    case kKeySuper_L: case kKeySuper_R: mask |= KeyModifierSuper; break;
    case kKeyMeta_L: case kKeyMeta_R: mask |= KeyModifierMeta; break;
    case kKeyAlt_L: case kKeyAlt_R: mask |= KeyModifierAlt; break;
    case kKeyAltGr: mask |= KeyModifierAltGr; break;
    }
  }
  return mask;
}

void Server::deliverInput(BaseClientProxy *target, deskonnect::input::Input input, bool physical, const std::string &lang, int count)
{
  using namespace deskonnect::input;
  auto &local = *m_computer;
  bool primary = target == m_primaryClient;
  if (primary && physical) return; // The server OS already received its own hardware event.
  const auto localModifiers = (localDevices.load() & Keyboard) ? local.getActiveModifiers() : 0;
  const auto mask = input.mask | sharedModifiers() | localModifiers;
  QScopedValueRollback<bool> tag(injecting, primary);
  switch (input.kind) {
  case Press: primary ? local.mouseDown(input.button) : target->mouseDown(input.button); break;
  case Lift: primary ? local.mouseUp(input.button) : target->mouseUp(input.button); break;
  case Wheel: primary ? local.mouseWheel(input.x, input.y) : target->mouseWheel(input.x, input.y); break;
  case KeyDown: primary ? local.keyDown(input.x, mask, input.button, "") : target->keyDown(input.x, mask, input.button, lang); break;
  case KeyUp: primary ? local.keyUp(input.x, mask, input.button) : target->keyUp(input.x, mask, input.button); break;
  case Repeat: primary ? local.keyRepeat(input.x, mask, 1, input.button, "") : target->keyRepeat(input.x, mask, count, input.button, lang); break;
  default: break;
  }
}

void Server::releaseInputs(BaseClientProxy *source, BaseClientProxy *target, int devices)
{
  using namespace deskonnect::input;
  for (auto it = m_heldInputs.begin(); it != m_heldInputs.end();) {
    auto current = it++;
    auto owner = std::get<0>(current->first);
    if ((devices & deviceFor(current->second.input.kind)) && (!source || owner == source) && (!target || current->second.target == target)) {
      auto input = current->second.input;
      input.kind = input.kind == Press ? Lift : KeyUp;
      routeInput(owner, input);
    }
  }
}

void Server::routeInput(BaseClientProxy *source, deskonnect::input::Input input, const std::string &lang, int count)
{
  using namespace deskonnect::input;
  if (input.kind == Granted) {
    if (m_inputSources.empty() && m_active == m_primaryClient) m_primaryClient->getCursorPos(m_x, m_y);
    m_inputSources.insert(source);
    receiving.store(true);
    return;
  }
  if (input.kind == PauseDevices) { releaseInputs(source, nullptr, input.x); return; }
  if (input.kind == Release) {
    m_inputSources.erase(source);
    releaseInputs(source, nullptr);
    receiving.store(!m_inputSources.empty());
    return;
  }
  if (input.kind == Motion || input.kind == Wheel) {
    input.x = std::clamp(input.x, -32767, 32767);
    input.y = std::clamp(input.y, -32767, 32767);
    if (input.kind == Wheel) deliverInput(m_active, input);
    else if (m_active != m_primaryClient) onMouseMoveSecondary(input.x, input.y);
    else {
      int32_t x = m_x, y = m_y, ax, ay, w, h;
      m_primaryClient->getShape(ax, ay, w, h);
      if (w < 1 || h < 1) return;
      x = std::clamp(x + input.x, ax, ax + w - 1);
      y = std::clamp(y + input.y, ay, ay + h - 1);
      if (!onMouseMovePrimary(x, y)) {
        QScopedValueRollback<bool> tag(injecting, true);
        m_computer->mouseMove(x, y);
      }
    }
    return;
  }
  const bool key = input.kind == KeyDown || input.kind == KeyUp || input.kind == Repeat;
  if (!input.button || input.button >= (key ? IKeyState::s_numButtons : NumButtonIDs)) return;
  const SourceButton identity{source, key, input.button};
  auto held = m_heldInputs.find(identity);
  if (input.kind == Press || input.kind == KeyDown) {
    if (held != m_heldInputs.end() || (key && (input.x < 1 || input.x > 0x10ffff))) return;
    uint16_t output = input.button;
    // Equal keys/buttons from different sources share one down/up pair at the destination.
    for (const auto &[owner, other] : m_heldInputs) {
      if (other.target == m_active && other.input.kind == input.kind &&
          (key ? other.input.x == input.x : other.input.button == input.button)) {
        m_heldInputs.emplace(identity, HeldInput{m_active, input, other.outputButton});
        return;
      }
    }
    if (key) {
      // Allocate from the top of the receiver's key map for remote sources.
      for (output = source == m_primaryClient ? input.button : IKeyState::s_numButtons - 1; output > 0; --output) {
        if (std::none_of(m_heldInputs.begin(), m_heldInputs.end(), [&](const auto &e) {
              return e.second.target == m_active && e.second.input.kind == KeyDown && e.second.outputButton == output;
            })) break;
      }
      if (!output) return;
    }
    m_heldInputs.emplace(identity, HeldInput{m_active, input, output});
    input.button = output;
    deliverInput(m_active, input, source == m_primaryClient, lang, count);
  } else if (held != m_heldInputs.end()) {
    auto saved = held->second;
    if (input.kind != Repeat) {
      m_heldInputs.erase(held);
      if (std::any_of(m_heldInputs.begin(), m_heldInputs.end(), [&](const auto &other) {
            return other.second.target == saved.target && other.second.input.kind == saved.input.kind &&
                   other.second.outputButton == saved.outputButton;
          })) return;
    }
    input.button = saved.outputButton;
    input.x = saved.input.x;
    deliverInput(saved.target, input, source == m_primaryClient, lang, count);
  }
}

void Server::onKeyDown(KeyID id, KeyModifierMask mask, KeyButton button, const std::string &lang, const char *computers)
{
  LOG_VERBOSE("onKeyDown id=%d mask=0x%04x button=0x%04x lang=%s", id, mask, button, lang.c_str());
  assert(m_active != nullptr);

  mask |= sharedModifiers();
  // relay
  if (!m_keyboardBroadcasting && IKeyState::KeyInfo::isDefault(computers)) {
    if (m_active != m_primaryClient && button && button < IKeyState::s_numButtons)
      routeInput(m_primaryClient, {deskonnect::input::KeyDown, int32_t(id), 0, button, uint16_t(mask)}, lang);
    else m_active->keyDown(id, mask, button, lang);
  } else {
    if (!computers && m_keyboardBroadcasting) {
      computers = m_keyboardBroadcastingComputers.c_str();
      if (IKeyState::KeyInfo::isDefault(computers)) {
        computers = "*";
      }
    }
    for (ClientList::const_iterator index = m_clients.begin(); index != m_clients.end(); ++index) {
      if (IKeyState::KeyInfo::contains(computers, index->first)) {
        index->second->keyDown(id, mask, button, lang);
        m_broadcastKeys[{index->second, button}] = id;
      }
    }
  }
}

void Server::onKeyUp(KeyID id, KeyModifierMask mask, KeyButton button, const char *computers)
{
  LOG_VERBOSE("onKeyUp id=%d mask=0x%04x button=0x%04x", id, mask, button);
  assert(m_active != nullptr);

  // relay
  if (!m_keyboardBroadcasting && IKeyState::KeyInfo::isDefault(computers)) {
    if (m_heldInputs.contains({m_primaryClient, true, button}))
      routeInput(m_primaryClient, {deskonnect::input::KeyUp, int32_t(id), 0, button, uint16_t(mask)});
    else m_active->keyUp(id, mask, button);
  } else {
    if (!computers && m_keyboardBroadcasting) {
      computers = m_keyboardBroadcastingComputers.c_str();
      if (IKeyState::KeyInfo::isDefault(computers)) {
        computers = "*";
      }
    }
    for (ClientList::const_iterator index = m_clients.begin(); index != m_clients.end(); ++index) {
      if (IKeyState::KeyInfo::contains(computers, index->first)) {
        index->second->keyUp(id, mask, button);
        m_broadcastKeys.erase({index->second, button});
      }
    }
  }
}

void Server::onKeyRepeat(KeyID id, KeyModifierMask mask, int32_t count, KeyButton button, const std::string &lang)
{
  LOG(
      (CLOG_VERBOSE "onKeyRepeat id=%d mask=0x%04x count=%d button=0x%04x lang=\"%s\"", id, mask, count, button,
       lang.c_str())
  );
  assert(m_active != nullptr);

  // relay
  if (m_heldInputs.contains({m_primaryClient, true, button}))
    routeInput(m_primaryClient, {deskonnect::input::Repeat, int32_t(id), 0, button, uint16_t(mask)}, lang, count);
  // A switch releases the old target. Repeats queued after that release must
  // never start typing on the newly focused computer.
  else if (!button || button >= IKeyState::s_numButtons || m_keyboardBroadcasting)
    m_active->keyRepeat(id, mask | sharedModifiers(), count, button, lang);
}

void Server::onMouseDown(ButtonID id)
{
  LOG_VERBOSE("onMouseDown id=%d", id);
  assert(m_active != nullptr);

  // relay
  if (m_active != m_primaryClient && id && id < NumButtonIDs) routeInput(m_primaryClient, {deskonnect::input::Press, 0, 0, id});
  else m_active->mouseDown(id);
}

void Server::onMouseUp(ButtonID id)
{
  LOG_VERBOSE("onMouseUp id=%d", id);
  assert(m_active != nullptr);

  // relay
  if (m_heldInputs.contains({m_primaryClient, false, id})) routeInput(m_primaryClient, {deskonnect::input::Lift, 0, 0, id});
  else m_active->mouseUp(id);
}

bool Server::onMouseMovePrimary(int32_t x, int32_t y)
{
  LOG_VERBOSE("onMouseMovePrimary %d,%d", x, y);

  // mouse move on primary (server's) computer
  if (m_active != m_primaryClient) {
    // stale event -- we're actually on a secondary computer
    return false;
  }

  // save last delta
  m_xDelta2 = m_xDelta;
  m_yDelta2 = m_yDelta;

  // save current delta
  m_xDelta = x - m_x;
  m_yDelta = y - m_y;

  // save position
  m_x = x;
  m_y = y;

  // get computer shape
  int32_t ax;
  int32_t ay;
  int32_t aw;
  int32_t ah;
  m_active->getShape(ax, ay, aw, ah);
  int32_t zoneSize = getJumpZoneSize(m_active);

  // clamp position to computer
  int32_t xc = x;
  int32_t yc = y;
  if (xc < ax + zoneSize) {
    xc = ax;
  } else if (xc >= ax + aw - zoneSize) {
    xc = ax + aw - 1;
  }
  if (yc < ay + zoneSize) {
    yc = ay;
  } else if (yc >= ay + ah - zoneSize) {
    yc = ay + ah - 1;
  }

  // see if we should change computers
  // when the cursor is in a corner, there may be a computer either
  // horizontally or vertically.  check both directions.
  using enum Direction;
  auto dirh = NoDirection;
  auto dirv = NoDirection;
  int32_t xh = x;
  int32_t yv = y;
  if (x < ax + zoneSize) {
    xh -= zoneSize;
    dirh = Left;
  } else if (x >= ax + aw - zoneSize) {
    xh += zoneSize;
    dirh = Right;
  }
  if (y < ay + zoneSize) {
    yv -= zoneSize;
    dirv = Top;
  } else if (y >= ay + ah - zoneSize) {
    yv += zoneSize;
    dirv = Bottom;
  }
  if (dirh == NoDirection && dirv == NoDirection) {
    // still on local computer
    noSwitch(x, y);
    return false;
  }

  // check both horizontally and vertically
  std::array<Direction, 2> dirs = {dirh, dirv};
  std::array<int32_t, 2> xs = {xh, x};
  std::array<int32_t, 2> ys = {y, yv};
  for (int i = 0; i < 2; ++i) {
    Direction dir = dirs.at(i);
    if (dir == NoDirection) {
      continue;
    }
    x = xs.at(i);
    y = ys.at(i);
    // get jump destination
    BaseClientProxy *newComputer = mapToNeighbor(m_active, dir, x, y);

    // should we switch or not?
    if (isSwitchOkay(newComputer, dir, x, y, xc, yc)) {
      // switch computer
      switchComputer(newComputer, x, y, false, dir);
      return true;
    }
  }

  return false;
}

void Server::onMouseMoveSecondary(int32_t dx, int32_t dy)
{
  LOG_VERBOSE("mouse move on secondary: %+d,%+d", dx, dy);

  // TODO: move this to client side and use a qt setting or cli arg instead of env var.
  const static auto adjustEnv = "DESKFLOW_MOUSE_ADJUSTMENT";
  if (const char *envVal = std::getenv(adjustEnv); envVal) {
    try {
      double multiplier = std::stod(envVal);
      dx = static_cast<int32_t>(std::round(dx * multiplier));
      dy = static_cast<int32_t>(std::round(dy * multiplier));
      LOG_VERBOSE("adjusted mouse x %.2f: %+d,%+d", multiplier, dx, dy);
    } catch (const std::exception &e) {
      LOG_ERR("invalid %s value: %s", adjustEnv, e.what());
    }
  }

  // mouse move on secondary (client's) computer
  assert(m_active != nullptr);
  if (m_active == m_primaryClient) {
    // stale event -- we're actually on the primary computer
    return;
  }

  // if doing relative motion on secondary computers and we're locked
  // to the computer (which activates relative moves) then send a
  // relative mouse motion.  when we're doing this we pretend as if
  // the mouse isn't actually moving because we're expecting some
  // program on the secondary computer to warp the mouse on us, so we
  // have no idea where it really is.
  if (m_relativeMoves && isLockedToComputerServer()) {
    LOG_VERBOSE("relative move on %s by %d,%d", getName(m_active).c_str(), dx, dy);
    m_active->mouseRelativeMove(dx, dy);
    return;
  }

  // save old position
  const int32_t xOld = m_x;
  const int32_t yOld = m_y;

  // save last delta
  m_xDelta2 = m_xDelta;
  m_yDelta2 = m_yDelta;

  // save current delta
  m_xDelta = dx;
  m_yDelta = dy;

  // accumulate motion
  m_x += dx;
  m_y += dy;

  // get computer shape
  int32_t ax;
  int32_t ay;
  int32_t aw;
  int32_t ah;
  m_active->getShape(ax, ay, aw, ah);

  // find direction of neighbor and get the neighbor
  bool jump = true;
  Direction dir = Direction::NoDirection;
  BaseClientProxy *newComputer;
  do {
    // clamp position to computer
    int32_t xc = m_x;
    int32_t yc = m_y;
    if (xc < ax) {
      xc = ax;
    } else if (xc >= ax + aw) {
      xc = ax + aw - 1;
    }
    if (yc < ay) {
      yc = ay;
    } else if (yc >= ay + ah) {
      yc = ay + ah - 1;
    }

    using enum Direction;
    if (m_x < ax) {
      dir = Left;
    } else if (m_x > ax + aw - 1) {
      dir = Right;
    } else if (m_y < ay) {
      dir = Top;
    } else if (m_y > ay + ah - 1) {
      dir = Bottom;
    } else {
      // we haven't left the computer
      newComputer = m_active;
      jump = false;

      // if waiting and mouse is not on the border we're waiting
      // on then stop waiting.  also if it's not on the border
      // then arm the double tap.
      if (m_switchComputer != nullptr) {
        bool clearWait;
        int32_t zoneSize = m_primaryClient->getJumpZoneSize();
        switch (m_switchDir) {
        case Left:
          clearWait = (m_x >= ax + zoneSize);
          break;

        case Right:
          clearWait = (m_x <= ax + aw - 1 - zoneSize);
          break;

        case Top:
          clearWait = (m_y >= ay + zoneSize);
          break;

        case Bottom:
          clearWait = (m_y <= ay + ah - 1 + zoneSize);
          break;

        default:
          clearWait = false;
          break;
        }
        if (clearWait) {
          // still on local computer
          noSwitch(m_x, m_y);
        }
      }

      // skip rest of block
      break;
    }

    // try to switch computer.  get the neighbor.
    newComputer = mapToNeighbor(m_active, dir, m_x, m_y);

    // see if we should switch
    if (!isSwitchOkay(newComputer, dir, m_x, m_y, xc, yc)) {
      newComputer = m_active;
      jump = false;
    }
  } while (false);

  if (jump) {
    int32_t newX = m_x;
    int32_t newY = m_y;

    // switch computers
    switchComputer(newComputer, newX, newY, false, dir);
  } else {
    // same computer.  clamp mouse to edge.
    m_x = xOld + dx;
    m_y = yOld + dy;
    if (m_x < ax) {
      m_x = ax;
      LOG_VERBOSE("clamp to left of \"%s\"", getName(m_active).c_str());
    } else if (m_x > ax + aw - 1) {
      m_x = ax + aw - 1;
      LOG_VERBOSE("clamp to right of \"%s\"", getName(m_active).c_str());
    }
    if (m_y < ay) {
      m_y = ay;
      LOG_VERBOSE("clamp to top of \"%s\"", getName(m_active).c_str());
    } else if (m_y > ay + ah - 1) {
      m_y = ay + ah - 1;
      LOG_VERBOSE("clamp to bottom of \"%s\"", getName(m_active).c_str());
    }

    // warp cursor if it moved.
    if (m_x != xOld || m_y != yOld) {
      LOG_VERBOSE("move on %s to %d,%d", getName(m_active).c_str(), m_x, m_y);
      m_active->mouseMove(m_x, m_y);
    }
  }
}

void Server::onMouseWheel(int32_t xDelta, int32_t yDelta)
{
  LOG_VERBOSE("onMouseWheel %+d,%+d", xDelta, yDelta);
  assert(m_active != nullptr);

  // relay
  m_active->mouseWheel(xDelta, yDelta);
}

bool Server::addClient(BaseClientProxy *client)
{
  std::string name = getName(client);
  if (m_clients.contains(name)) {
    return false;
  }

  // add event handlers
  m_events->addHandler(EventTypes::ComputerShapeChanged, client->getEventTarget(), [this, client](const auto &) {
    handleShapeChanged(client);
  });
  m_events->addHandler(EventTypes::ClipboardGrabbed, client->getEventTarget(), [this, client](const auto &e) {
    handleClipboardGrabbed(e, client);
  });
  m_events->addHandler(EventTypes::ClipboardChanged, client->getEventTarget(), [this, client](const auto &e) {
    handleClipboardChanged(e, client);
  });

  // add to list
  m_clientSet.insert(client);
  m_clients.try_emplace(name, client);

  const auto computerName = QString::fromStdString(name);
  if (!m_screenNumbers.contains(computerName)) {
    int number = 1;
    while (m_screenNumbers.values().contains(number)) ++number;
    m_screenNumbers.insert(computerName, number);
    Settings::setValue("navigation/numbers", m_screenNumbers);
  }
  publishFocus();
  // initialize client data
  int32_t x;
  int32_t y;
  client->getCursorPos(x, y);
  client->setJumpCursorPos(x, y);

  // tell primary client about the active sides
  m_primaryClient->reconfigure(getActivePrimarySides());

  return true;
}

bool Server::removeClient(BaseClientProxy *client)
{
  using enum EventTypes;
  // return false if not in list
  ClientSet::iterator i = m_clientSet.find(client);
  if (i == m_clientSet.end()) {
    return false;
  }

  // remove event handlers
  m_events->removeHandler(ComputerShapeChanged, client->getEventTarget());
  m_events->removeHandler(ClipboardGrabbed, client->getEventTarget());
  m_events->removeHandler(ClipboardChanged, client->getEventTarget());

  m_inputSources.erase(client);
  std::erase_if(m_broadcastKeys, [client](const auto &entry) { return entry.first.first == client; });
  releaseInputs(client, nullptr);
  releaseInputs(nullptr, client);
  deskonnect::input::receiving.store(!m_inputSources.empty());
  if (auto *peer = dynamic_cast<ClientProxy1_0 *>(client)) peer->sharedInput = {};
  // remove from list
  if (m_selectedComputer == getName(client) || client == m_active) finishSelector(false);
  m_clients.erase(getName(client));
  m_clientSet.erase(i);

  return true;
}

void Server::closeClient(BaseClientProxy *client, const char *msg)
{
  assert(client != m_primaryClient);
  assert(msg != nullptr);

  // send message to client.  this message should cause the client
  // to disconnect.  we add this client to the closed client list
  // and install a timer to remove the client if it doesn't respond
  // quickly enough.  we also remove the client from the active
  // client list since we're not going to listen to it anymore.
  // note that this method also works on clients that are not in
  // the m_clients list.  adoptClient() may call us with such a
  // client.
  LOG_INFO("disconnecting client \"%s\"", getName(client).c_str());

  // send message
  // FIXME -- avoid type cast (kinda hard, though)
  auto clientProxy = static_cast<ClientProxy *>(client);
  clientProxy->close(msg);

  // install timer.  wait timeout seconds for client to close.
  double timeout = 5.0;
  EventQueueTimer *timer = m_events->newOneShotTimer(timeout, nullptr);
  m_events->addHandler(EventTypes::Timer, timer, [this, client](const auto &) { handleClientCloseTimeout(client); });

  // move client to closing list
  removeClient(client);

  m_oldClients.try_emplace(client, timer);

  // if this client is the active computer then we have to
  // jump off of it
  forceLeaveClient(client);
}

void Server::closeClients(const ServerConfig &config)
{
  // collect the clients that are connected but are being dropped
  // from the configuration (or who's canonical name is changing).
  using RemovedClients = std::set<BaseClientProxy *>;
  RemovedClients removed;
  for (auto index = m_clients.begin(); index != m_clients.end(); ++index) {
    if (!config.isCanonicalName(index->first)) {
      removed.insert(index->second);
    }
  }

  // don't close the primary client
  removed.erase(m_primaryClient);

  // now close them.  we collect the list then close in two steps
  // because closeClient() modifies the collection we iterate over.
  for (auto &client : removed) {
    closeClient(client, kMsgCClose);
  }
}

void Server::removeActiveClient(BaseClientProxy *client)
{
  if (removeClient(client)) {
    forceLeaveClient(client);
    m_events->removeHandler(EventTypes::ClientProxyDisconnected, client);
    if (m_clients.size() == 1 && m_oldClients.empty()) {
      m_events->addEvent(Event(EventTypes::ServerDisconnected, this));
    }
  }
}

void Server::removeOldClient(BaseClientProxy *client)
{
  using enum EventTypes;
  OldClients::iterator i = m_oldClients.find(client);
  if (i != m_oldClients.end()) {
    m_events->removeHandler(ClientProxyDisconnected, client);
    m_events->removeHandler(Timer, i->second);
    m_events->deleteTimer(i->second);
    m_oldClients.erase(i);
    if (m_clients.size() == 1 && m_oldClients.empty()) {
      m_events->addEvent(Event(ServerDisconnected, this));
    }
  }
}

void Server::forceLeaveClient(const BaseClientProxy *client)
{
  if (const auto *active = (m_activeSaver != nullptr) ? m_activeSaver : m_active; active == client) {
    // record new position (center of primary computer)
    m_primaryClient->getCursorCenter(m_x, m_y);

    // stop waiting to switch to this client
    if (active == m_switchComputer) {
      stopSwitch();
    }

    // don't notify active computer since it has probably already
    // disconnected.
    LOG(
        (CLOG_INFO "jump from \"%s\" to \"%s\" at %d,%d", getName(active).c_str(), getName(m_primaryClient).c_str(),
         m_x, m_y)
    );

    // cut over
    finishSelector(false);
    m_active = m_primaryClient;
    publishFocus();

    // enter new computer (unless we already have because of the
    // screen saver)
    if (m_activeSaver == nullptr) {
      m_primaryClient->enter(m_x, m_y, m_seqNum, m_primaryClient->getToggleMask(), false);
    }
  }

  // if this computer had the cursor when the screen saver activated
  // then we can't switch back to it when the screen saver
  // deactivates.
  if (m_activeSaver == client) {
    m_activeSaver = nullptr;
  }

  // tell primary client about the active sides
  m_primaryClient->reconfigure(getActivePrimarySides());
}
