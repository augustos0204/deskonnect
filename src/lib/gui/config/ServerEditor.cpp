// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
#include "ServerConfig.h"
#include "common/Settings.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>

namespace {
const QStringList flags{Settings::Server::EnableClipboard, Settings::Server::EnableSwitchDelay, Settings::Server::EnableSwitchDoubleTap,
                        Settings::Server::DefaultLockToComputerState, Settings::Server::DisableLockToComputer, Settings::Server::RelativeMouseMoves,
                        Settings::Server::EnableHeartbeat, Settings::Server::Win32KeepForeground};
const QStringList numbers{Settings::Server::ClipboardSize, Settings::Server::SwitchDelay, Settings::Server::SwitchDoubleTap, Settings::Server::Heartbeat};

QJsonObject actionData(const Action &a)
{
  return {{"type", a.type()}, {"key", a.keySequence().editorText()}, {"screen", a.switchComputerName()},
          {"targets", QJsonArray::fromStringList(a.haveComputers() ? a.typeComputerNames() : QStringList{})},
          {"direction", a.switchDirection()}, {"lock", a.lockCursorMode()}, {"release", a.activeOnRelease()}};
}

QJsonObject shortcutData(const Hotkey &shortcut)
{
  QJsonArray actions;
  for (const auto &action : shortcut.actions()) actions.append(actionData(action));
  return {{"key", shortcut.keySequence().editorText()}, {"actions", actions}};
}

bool readAction(const QJsonObject &data, const QSet<QString> &screens, Action &action)
{
  const int type = data.value("type").toInt(-1);
  if (type < 0 || type > int(Action::Type::mousebutton) || !data.value("release").isBool()) return false;
  action.setType(type);
  action.setActiveOnRelease(data.value("release").toBool());
  action.setRestartServer(type == int(Action::Type::restartAllConnections));
  if (type <= int(Action::Type::keystroke) || type >= int(Action::Type::mouseDown)) {
    const auto seq = KeySequence::fromEditorText(data.value("key").toString());
    if (!seq.valid() || seq.isMouseButton() != (type >= int(Action::Type::mouseDown))) return false;
    action.setKeySequence(seq);
    if (!data.value("targets").isArray()) return false;
    for (const auto &target : data.value("targets").toArray()) {
      if (!screens.contains(target.toString()) || seq.isMouseButton()) return false;
      action.addComputer(target.toString());
    }
    action.setHaveComputers(!action.typeComputerNames().isEmpty());
  } else if (type == int(Action::Type::switchToComputer)) {
    const auto screen = data.value("screen").toString();
    if (!screens.contains(screen)) return false;
    action.setSwitchComputerName(screen);
  } else if (type == int(Action::Type::switchInDirection)) {
    const auto direction = data.value("direction").toInt(-1);
    if (direction < 0 || direction > 3) return false;
    action.setSwitchDirection(direction);
  } else if (type == int(Action::Type::lockCursorToComputer)) {
    const auto lock = data.value("lock").toInt(-1);
    if (lock < 0 || lock > 2) return false;
    action.setLockCursorMode(lock);
  }
  return true;
}
}

QStringList ServerConfig::navigationKeys()
{
  const auto keys = Settings::value("navigation/keys").toStringList();
  return keys.size() == 3 ? keys : QStringList{"Control+Alt+Right", "Control+Alt+Up", "Control+Meta"};
}

QJsonObject ServerConfig::editorOptions() const
{
  QJsonObject options, aliases, corners, keyboards;
  options.insert(Settings::Server::Protocol, Settings::value(Settings::Server::Protocol).toString());
  for (const auto &key : flags) options.insert(key, Settings::value(key).toBool());
  for (const auto &key : numbers) options.insert(key, Settings::value(key).toInt());
  for (const auto &pc : m_computers) {
    if (pc.isNull()) continue;
    aliases.insert(pc.name(), QJsonArray::fromStringList(pc.aliases()));
    QJsonArray mods, fixes;
    for (int i = 0; i < 6; ++i) mods.append(pc.modifier(i));
    for (bool fix : pc.fixes()) fixes.append(fix);
    keyboards.insert(pc.name(), QJsonObject{{"modifiers", mods}, {"fixes", fixes},
      {"weakFocus", Settings::value(Settings::Computer::WeakX11Focus.arg(pc.name())).toBool()}});
    QJsonArray blocked;
    for (bool block : pc.switchCorners()) blocked.append(block);
    corners.insert(pc.name(), QJsonObject{{"blocked", blocked}, {"size", pc.switchCornerSize()}});
  }
  QJsonArray shortcuts;
  for (const auto &hk : m_Hotkeys) shortcuts.append(shortcutData(hk));
  return {{"options", options}, {"aliases", aliases}, {"corners", corners}, {"keyboards", keyboards}, {"shortcuts", shortcuts}, {"navigationKeys", QJsonArray::fromStringList(navigationKeys())}};
}

QString ServerConfig::applyEditorOptions(const QJsonObject &data)
{
  const auto options = data.value("options").toObject();
  const auto keyboards = data.value("keyboards").toObject();
  const auto corners = data.value("corners").toObject();
  const auto aliases = data.value("aliases").toObject();
  const auto shortcuts = data.value("shortcuts");
  if (!Settings::isWritable() || useExternalConfig()) return QObject::tr("Este perfil permite apenas leitura.");
  for (const auto &key : flags)
    if (!options.value(key).isBool()) return QObject::tr("Opção de servidor inválida.");
  for (const auto &key : numbers) {
    const int value = options.value(key).toInt(-1);
    const bool heartbeat = key == Settings::Server::Heartbeat;
    const int min = heartbeat ? 1000 : key == Settings::Server::ClipboardSize ? 0 : 10;
    if (value < min || value > (heartbeat ? 30000 : 10000))
      return QObject::tr("Limite ou intervalo inválido.");
  }
  if (options.value(Settings::Server::EnableClipboard).toBool() && options.value(Settings::Server::ClipboardSize).toInt() == 0)
    return QObject::tr("Informe um limite de clipboard maior que zero.");

  const auto protocol = options.value(Settings::Server::Protocol).toString();
  if (networkProtocolFromString(protocol) == NetworkProtocol::Unknown)
    return QObject::tr("Escolha o protocolo Synergy ou Barrier.");
  QSet<QString> screens, names;
  for (const auto &pc : m_computers) {
    if (pc.isNull()) continue;
    screens.insert(pc.name());
    names.insert(pc.name().toCaseFolded());
  }
  if (!data.value("aliases").isObject() || aliases.size() != screens.size())
    return QObject::tr("A lista de computadores mudou.");
  static const QRegularExpression hostname(R"(^[\w](?:[\w-]*[\w])?(?:\.[\w](?:[\w-]*[\w])?)*\.?$)");
  for (auto it = aliases.begin(); it != aliases.end(); ++it) {
    if (!screens.contains(it.key()) || !it.value().isArray()) return QObject::tr("Computador desconhecido.");
    for (const auto &value : it.value().toArray()) {
      const auto name = value.toString();
      if (!hostname.match(name).hasMatch() || name.size() > 253 || names.contains(name.toCaseFolded()))
        return QObject::tr("Alias inválido ou repetido: %1").arg(name);
      names.insert(name.toCaseFolded());
    }
  }

  if (corners.keys() != aliases.keys()) return QObject::tr("Confira os cantos de cada computador.");
  for (const auto &value : corners) {
    const auto corner = value.toObject();
    const auto size = corner.value("size").toInt(-1);
    const auto blocked = corner.value("blocked").toArray();
    if (size < 0 || size > 999 || blocked.size() != 4 ||
        !std::all_of(blocked.begin(), blocked.end(), [](const QJsonValue &v) { return v.isBool(); }))
      return QObject::tr("Dimensão ou seleção de cantos inválida.");
  }
  if (keyboards.keys() != aliases.keys()) return QObject::tr("Confira o teclado de cada computador.");
  for (const auto &value : keyboards) {
    const auto keyboard = value.toObject();
    const auto mods = keyboard.value("modifiers").toArray();
    const auto fixes = keyboard.value("fixes").toArray();
    if (mods.size() != 6 || fixes.size() != 4 || !keyboard.value("weakFocus").isBool() ||
        !std::all_of(mods.begin(), mods.end(), [](const QJsonValue &v) { return v.toInt(-1) >= 0 && v.toInt(-1) <= 6; }) ||
        !std::all_of(fixes.begin(), fixes.end(), [](const QJsonValue &v) { return v.isBool(); }))
      return QObject::tr("Modificador ou opção de compatibilidade inválida.");
  }
  QStringList bindings;
  const auto navigation = data.value("navigationKeys").toArray();
  if (navigation.size() != 3) return QObject::tr("Informe as três combinações.");
  QStringList selectorModifiers;
  for (const auto &item : navigation) {
    auto parts = item.toString().trimmed().split('+');
    QStringList modifiers;
    const QStringList order{"Control","Alt","Shift","Meta"};
    while (!parts.isEmpty()) {
      auto token = parts.front().trimmed();
      if (token.compare("Ctrl", Qt::CaseInsensitive) == 0) token = "Control";
      const auto it = std::find_if(order.begin(), order.end(), [&](const auto &m){ return !m.compare(token, Qt::CaseInsensitive); });
      if (it == order.end()) break;
      if (modifiers.contains(*it)) return QObject::tr("Modificador repetido.");
      modifiers.append(*it);
      parts.pop_front();
    }
    QStringList normalized;
    for (const auto &m : order) if (modifiers.contains(m)) normalized.append(m);
    if (bindings.size() == 2) selectorModifiers = normalized;
    if (parts.size() == 1) {
      const auto key = KeySequence::fromEditorText(parts.front());
      if (!key.valid() || key.isMouseButton()) return QObject::tr("Tecla inválida.");
      normalized.append(key.toString());
    } else if (!parts.isEmpty() || bindings.size() != 2 || modifiers.size() < 2)
      return QObject::tr("Combinação de teclas inválida.");
    if (modifiers.isEmpty() || bindings.contains(normalized.join('+')))
      return QObject::tr("Use um modificador e uma combinação diferente para cada atalho.");
    bindings.append(normalized.join('+'));
  }
  const QStringList selectorKeys{"Left","Right","Up","Down","Escape","1","2","3","4","5","6","7","8","9"};
  for (const auto &key : selectorKeys) {
    if (bindings.contains(selectorModifiers.join('+') + '+' + key, Qt::CaseInsensitive))
      return QObject::tr("Esta combinação já é usada para navegar dentro do seletor.");
  }
  HotkeyList updated;
  QSet<QString> triggers;
  if (!shortcuts.isArray()) return QObject::tr("Lista de atalhos inválida.");
  for (const auto &value : shortcuts.toArray()) {
    const auto row = value.toObject();
    const auto key = row.value("key").toString();
    Hotkey hk;
    const Hotkey *existing = nullptr;
    for (const auto &old : m_Hotkeys)
      if (old.keySequence().editorText() == key) { existing = &old; break; }
    hk.setKeySequence(existing ? existing->keySequence() : KeySequence::fromEditorText(key));
    const auto trigger = hk.text();
    if (!hk.keySequence().valid() || triggers.contains(trigger))
      return QObject::tr("Combinação inválida ou repetida: %1").arg(key);
    triggers.insert(trigger);
    if (existing && shortcutData(*existing) == row) { updated.append(*existing); continue; }
    if (!row.value("actions").isArray() || row.value("actions").toArray().isEmpty())
      return QObject::tr("Adicione uma ação ao atalho %1.").arg(key);
    for (const auto &item : row.value("actions").toArray()) {
      Action action;
      bool preserved = false;
      if (existing) {
        for (const auto &old : existing->actions()) {
          if (actionData(old) == item.toObject()) { action = old; preserved = true; break; }
        }
      }
      if (!preserved && !readAction(item.toObject(), screens, action))
        return QObject::tr("Confira a ação e o destino do atalho %1.").arg(key);
      if (hk.actions().contains(action)) return QObject::tr("Ação repetida no atalho %1.").arg(key);
      hk.addAction(action);
    }
    updated.append(hk);
  }

  // All fields and cross-references are valid before touching the live profile.
  if (options.value(Settings::Server::EnableClipboard).toBool() != Settings::value(Settings::Server::EnableClipboard).toBool()) {
    Settings::setValue(Settings::Server::XdpRestoreToken, QString());
    Settings::setValue(Settings::Server::XdpClipboardRetried, false);
  }
  for (const auto &key : flags) Settings::setValue(key, options.value(key).toBool());
  for (const auto &key : numbers) Settings::setValue(key, options.value(key).toInt());
  Settings::setValue(Settings::Server::Protocol, protocol);
  for (auto &pc : m_computers) {
    if (pc.isNull()) continue;
    pc.aliases() = aliases.value(pc.name()).toVariant().toStringList();
    const auto corner = corners.value(pc.name()).toObject();
    const auto keyboard = keyboards.value(pc.name()).toObject();
    const auto mods = keyboard.value("modifiers").toArray();
    const auto fixes = keyboard.value("fixes").toArray();
    for (int i = 0; i < 6; ++i) pc.setModifier(static_cast<KeyboardModifier>(i), mods.at(i).toInt());
    for (int i = 0; i < 4; ++i) pc.setFix(static_cast<Fix>(i), fixes.at(i).toBool());
    Settings::setValue(Settings::Computer::WeakX11Focus.arg(pc.name()), keyboard.value("weakFocus").toBool());
    pc.setSwitchCornerSize(corner.value("size").toInt());
    const auto blocked = corner.value("blocked").toArray();
    for (int i = 0; i < 4; ++i) pc.setSwitchCorner(static_cast<SwitchCorner>(i), blocked.at(i).toBool());
  }
  Settings::setValue("navigation/keys", bindings);
  m_Hotkeys = updated;
  commit();
  Settings::save(false);
  return {};
}
