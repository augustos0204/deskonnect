/*
 * Deskflow -- mouse and keyboard sharing utility
 * SPDX-FileCopyrightText: (C) 2025 - 2026 Chris Rizzitello <sithlord48@gmail.com>
 * SPDX-FileCopyrightText: (C) 2012 Synergy App Ltd
 * SPDX-FileCopyrightText: (C) 2008 Volker Lanz <vl@fidra.de>
 * SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
 */

#include "ServerConfig.h"

#include "common/Hotkey.h"
#include "common/Settings.h"

#include <QRegularExpression>
#include <QPoint>
#include <QSet>
#include <QSaveFile>
#include <algorithm>

using enum ComputerConfig::SwitchCorner;
using enum ComputerConfig::Fix;

static const struct
{
  int x;
  int y;
  const char *name;
} neighbourDirs[] = {
    {1, 0, "right"},
    {-1, 0, "left"},
    {0, -1, "up"},
    {0, 1, "down"},

};

const int serverDefaultIndex = 7;

ServerConfig::ServerConfig(int columns, int rows) : m_computers(columns), m_columns(columns), m_rows(rows)
{
  recall();
}

bool ServerConfig::save(const QString &fileName) const
{
  QSaveFile file(fileName);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
    return false;

  save(file);
  return file.commit();
}

bool ServerConfig::operator==(const ServerConfig &sc) const
{
  return m_computers == sc.m_computers && //
         m_Hotkeys == sc.m_Hotkeys;       //
}

void ServerConfig::save(QIODevice &file) const
{
  QTextStream outStream(&file);
  outStream << *this;
}

void ServerConfig::setupComputers()
{
  computers().clear();
  hotkeys().clear();

  // There must always be computer objects for each cell in the computers QList.
  // Unused computers are identified by having an empty name.
  for (int i = 0; i < m_columns * m_rows; i++)
    addComputer(Computer());
}

void ServerConfig::commit()
{
  qDebug("committing server config");

  settings().beginGroup("internalConfig");
  settings().remove("");

  settings().beginWriteArray("screens");
  for (int i = 0; i < computers().size(); i++) {
    settings().setArrayIndex(i);
    const auto &computer = computers()[i];
    computer.saveSettings(settings());
    auto computerName = Settings::value(Settings::Core::ComputerName).toString();
    if (computer.isServer() && computerName != computer.name()) {
      Settings::setValue(Settings::Core::ComputerName, computer.name());
    }
  }
  settings().endArray();

  settings().beginWriteArray("hotkeys");
  for (int i = 0; i < hotkeys().size(); i++) {
    settings().setArrayIndex(i);
    hotkeys()[i].saveSettings(settings().get());
  }
  settings().endArray();

  settings().endGroup();
}

void ServerConfig::recall()
{
  qDebug("recalling server config");

  settings().beginGroup("internalConfig");

  m_columns = Settings::value(Settings::Server::GridWidth).toInt();
  m_rows = Settings::value(Settings::Server::GridHeight).toInt();

  // we need to know the number of columns and rows before we can set up
  // ourselves
  setupComputers();

  int numComputers = settings().beginReadArray("screens");
  Q_ASSERT(numComputers <= computers().size());
  for (int i = 0; i < numComputers; i++) {
    settings().setArrayIndex(i);
    computers()[i].loadSettings(settings());
    if (getServerName() == computers()[i].name()) {
      computers()[i].markAsServer();
    }
  }
  settings().endArray();

  int numHotkeys = settings().beginReadArray("hotkeys");
  for (int i = 0; i < numHotkeys; i++) {
    settings().setArrayIndex(i);
    Hotkey h;
    h.loadSettings(settings().get());
    hotkeys().append(h);
  }
  settings().endArray();

  settings().endGroup();
}

int ServerConfig::adjacentComputerIndex(int idx, int deltaColumn, int deltaRow) const
{
  if (computers()[idx].isNull())
    return -1;

  // if we're at the left or right end of the table, don't find results going
  // further left or right
  if ((deltaColumn > 0 && (idx + 1) % m_columns == 0) || (deltaColumn < 0 && idx % m_columns == 0))
    return -1;

  int arrayPos = idx + deltaColumn + deltaRow * m_columns;

  if (arrayPos >= computers().size() || arrayPos < 0)
    return -1;

  return arrayPos;
}

QTextStream &operator<<(QTextStream &outStream, const ServerConfig &config)
{
  outStream << "section: links" << Qt::endl;

  for (int i = 0; const auto &computer : config.computers()) {
    if (!computer.isNull()) {
      outStream << "\t" << computer.name() << ":\n";
      for (const auto &neighbour : std::as_const(neighbourDirs)) {
        int idx = config.adjacentComputerIndex(i, neighbour.x, neighbour.y);
        if (idx != -1 && !config.computers()[idx].isNull())
          outStream << "\t\t" << neighbour.name << " = " << config.computers()[idx].name() << Qt::endl;
      }
    }
    i++;
  }

  outStream << "end" << Qt::endl << Qt::endl;

  outStream << "section: options" << Qt::endl;

  auto keys = ServerConfig::navigationKeys();
  for (auto &key : keys) key.replace("Meta", "Super");
  outStream << "\tkeystroke(" << keys[0] << ") = switchToNextScreen()\n"
            << "\tkeystroke(" << keys[1] << ") = lockCursorToScreen(toggle)\n"
            << "\tkeystroke(" << keys[2] << ") = chooseScreen()\n";
  const auto signature = [](QString key) {
    auto parts = key.replace("Meta", "Super").toLower().split('+');
    parts.sort();
    return parts.join('+');
  };
  QSet<QString> managed;
  for (const auto &key : keys) managed.insert(signature(key));
  for (const Hotkey &hotkey : config.hotkeys()) {
    // Retain legacy rules in the profile; the three managed bindings take precedence.
    if (!managed.contains(signature(hotkey.keySequence().toString()))) outStream << hotkey;
  }

  outStream << "end" << Qt::endl << Qt::endl;

  return outStream;
}

int ServerConfig::numComputers() const
{
  int rval = 0;

  for (const Computer &s : computers()) {
    if (!s.isNull())
      rval++;
  }

  return rval;
}

QString ServerConfig::getServerName() const
{
  return Settings::value(Settings::Core::ComputerName).toString();
}

void ServerConfig::updateServerName()
{
  for (auto &computer : computers()) {
    if (computer.isServer()) {
      computer.setName(Settings::value(Settings::Core::ComputerName).toString());
      break;
    }
  }
}

QString ServerConfig::configFile() const
{
  return Settings::value(Settings::Server::ExternalConfigFile).toString();
}

bool ServerConfig::useExternalConfig() const
{
  return Settings::value(Settings::Server::ExternalConfig).toBool();
}

bool ServerConfig::isFull() const
{
  bool isFull = true;

  for (const auto &computer : computers()) {
    if (computer.isNull()) {
      isFull = false;
      break;
    }
  }

  return isFull;
}

bool ServerConfig::computerExists(const QString &computerName) const
{
  bool isExists = false;

  for (const auto &computer : computers()) {
    if (!computer.isNull() && computer.name() == computerName) {
      isExists = true;
      break;
    }
  }

  return isExists;
}

void ServerConfig::addClient(const QString &clientName)
{
  int serverIndex = -1;
  const auto computerName = Settings::value(Settings::Core::ComputerName).toString();

  if (findComputerName(computerName, serverIndex)) {
    m_computers[serverIndex].markAsServer();
  } else {
    fixNoServer(computerName, serverIndex);
  }

  m_computers.addComputerByPriority(Computer(clientName));
}

QString ServerConfig::changeComputer(const QString &name, const QString &replacement, bool remove)
{
  if (!Settings::isWritable() || useExternalConfig()) return QObject::tr("O perfil interno precisa permitir edição.");
  const bool local = name == getServerName();
  int index = -1;
  if (name.isEmpty() || (!findComputerName(name, index) && !local)) return QObject::tr("Computador desconhecido.");
  if (remove && local) return QObject::tr("O computador local precisa permanecer na mesa.");
  if (!remove) {
    static const QRegularExpression valid(R"(^[A-Za-z0-9_](?:[A-Za-z0-9_-]*[A-Za-z0-9_])?(?:\.[A-Za-z0-9_](?:[A-Za-z0-9_-]*[A-Za-z0-9_])?)*$)");
    if (replacement.size() > 253 || !valid.match(replacement).hasMatch() ||
        (local && (!replacement.front().isLetterOrNumber() || !replacement.back().isLetterOrNumber())))
      return QObject::tr("Informe um nome de computador válido.");
    if (name == replacement) return {};
    if (replacement.compare(getServerName(), Qt::CaseInsensitive) == 0 && !local)
      return QObject::tr("Este nome já está em uso.");
    for (const auto &pc : std::as_const(m_computers)) {
      if ((pc.name() != name && pc.name().compare(replacement, Qt::CaseInsensitive) == 0) ||
          pc.aliases().contains(replacement, Qt::CaseInsensitive)) return QObject::tr("Este nome ou alias já está em uso.");
    }
  }
  if (remove) {
    QSet<int> remaining;
    for (int i = 0; i < m_computers.size(); ++i)
      if (i != index && !m_computers.at(i).isNull()) remaining.insert(i);
    if (!remaining.isEmpty()) {
      QList<int> connected{*remaining.begin()};
      remaining.remove(connected.first());
      for (int i = 0; i < connected.size(); ++i) {
        for (const auto &d : neighbourDirs) {
          const int next = adjacentComputerIndex(connected.at(i), d.x, d.y);
          if (remaining.remove(next)) connected.append(next);
        }
      }
      if (!remaining.isEmpty()) return QObject::tr("Reposicione as telas antes de remover para que continuem ligadas.");
    }
  }
  QStringList affected{name};
  if (remove && index >= 0) affected.append(m_computers.at(index).aliases());
  for (int h = m_Hotkeys.size() - 1; h >= 0; --h) {
    auto &hk = m_Hotkeys[h];
    for (int a = hk.actions().size() - 1; a >= 0; --a) {
      auto &action = hk.actionAt(a);
      if (affected.contains(action.switchComputerName(), Qt::CaseInsensitive)) {
        if (remove && action.type() == int(Action::Type::switchToComputer)) {
          hk.removeActionAt(a);
          continue;
        }
        action.setSwitchComputerName(remove ? QString() : replacement);
      }
      bool removedTarget = false;
      const auto originalTargets = action.typeComputerNames();
      for (const auto &target : originalTargets) {
        if (!affected.contains(target, Qt::CaseInsensitive)) continue;
        action.removeComputer(target);
        if (!remove) action.addComputer(replacement);
        removedTarget = true;
      }
      if (removedTarget && action.haveComputers() && action.typeComputerNames().isEmpty()) hk.removeActionAt(a);
    }
    if (hk.actions().isEmpty()) m_Hotkeys.removeAt(h);
  }
  auto numbers = Settings::value("navigation/numbers").toMap();
  if (numbers.contains(name)) {
    const auto number = numbers.take(name);
    if (!remove) numbers.insert(replacement, number);
    Settings::setValue("navigation/numbers", numbers);
  }
  auto &ini = settings().get();
  const auto oldGroup = QStringLiteral("computer_") + name;
  // Preserve per-computer and future settings which the map model does not own.
  ini.beginGroup(oldGroup);
  QVariantMap values;
  for (const auto &key : ini.allKeys()) values.insert(key, ini.value(key));
  ini.endGroup();
  ini.remove(oldGroup);
  if (!remove) {
    for (auto it = values.cbegin(); it != values.cend(); ++it)
      ini.setValue("computer_" + replacement + "/" + it.key(), it.value());
    if (index >= 0) m_computers[index].setName(replacement);
    if (local) Settings::setValue(Settings::Core::ComputerName, replacement);
  } else {
    m_computers[index] = Computer();
  }
  commit();
  Settings::save(false);
  return {};
}

QString ServerConfig::moveComputer(const QString &source, const QString &anchor, const QString &side)
{
  if (useExternalConfig() || m_columns <= 0 || m_rows <= 0)
    return QObject::tr("Esta disposição não pode ser editada.");
  int from, to;
  if (source.isEmpty() || anchor.isEmpty() || source == anchor ||
      !findComputerName(source, from) || !findComputerName(anchor, to))
    return QObject::tr("Selecione dois computadores diferentes.");
  const auto direction = std::find_if(std::begin(neighbourDirs), std::end(neighbourDirs),
                                      [&](const auto &d) { return side == d.name; });
  if (direction == std::end(neighbourDirs)) return QObject::tr("Borda inválida.");

  const QPoint dest(to % m_columns + direction->x, to / m_columns + direction->y);
  QHash<QPoint, int> cells;
  for (int i = 0; i < m_computers.size(); ++i) {
    if (i != from && !m_computers[i].isNull()) cells.insert({i % m_columns, i / m_columns}, i);
  }
  if (cells.contains(dest)) return QObject::tr("Esta borda já está ocupada.");
  cells.insert(dest, from);
  QList<QPoint> queue{dest};
  QSet<QPoint> visited{dest};
  for (qsizetype i = 0; i < queue.size(); ++i) {
    for (const auto &d : neighbourDirs) {
      const auto next = queue.at(i) + QPoint(d.x, d.y);
      if (cells.contains(next) && !visited.contains(next)) {
        visited.insert(next);
        queue.append(next);
      }
    }
  }
  if (visited.size() != cells.size()) return QObject::tr("Essa mudança deixaria computadores isolados.");

  // Shift the whole layout one cell when snapping just outside the old bounds.
  const QPoint shift(dest.x() < 0 ? 1 : dest.x() >= m_columns ? -1 : 0,
                     dest.y() < 0 ? 1 : dest.y() >= m_rows ? -1 : 0);
  ComputerList updated(m_columns);
  updated.resize(m_computers.size());
  for (auto it = cells.cbegin(); it != cells.cend(); ++it) {
    const auto pos = it.key() + shift;
    if (pos.x() < 0 || pos.x() >= m_columns || pos.y() < 0 || pos.y() >= m_rows)
      return QObject::tr("A disposição excede o tamanho da mesa.");
    updated[pos.y() * m_columns + pos.x()] = m_computers.at(it.value());
  }
  m_computers = updated;
  return {};
}

void ServerConfig::setConfigFile(const QString &configFile) const
{
  Settings::setValue(Settings::Server::ExternalConfigFile, configFile);
}

void ServerConfig::setUseExternalConfig(bool useExternalConfig) const
{
  Settings::setValue(Settings::Server::ExternalConfig, useExternalConfig);
}

bool ServerConfig::findComputerName(const QString &name, int &index)
{
  bool found = false;
  for (int i = 0; i < computers().size(); i++) {
    if (!computers()[i].isNull() && computers()[i].name().compare(name) == 0) {
      index = i;
      found = true;
      break;
    }
  }
  return found;
}

bool ServerConfig::fixNoServer(const QString &name, int &index)
{
  bool fixed = false;
  if (computers()[serverDefaultIndex].isNull()) {
    m_computers[serverDefaultIndex].setName(name);
    m_computers[serverDefaultIndex].markAsServer();
    index = serverDefaultIndex;
    fixed = true;
  }

  return fixed;
}

QSettingsProxy &ServerConfig::settings()
{
  return Settings::proxy();
}
