// SPDX-FileCopyrightText: (C) 2026 Deskflow Developers
// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception

#pragma once

#include <QJsonObject>
#include <QNetworkInterface>

namespace deskflow::discovery {

QList<QNetworkAddressEntry> localDiscoveryNetworks();
void appendLocalServers(QJsonObject &result, const QList<QNetworkAddressEntry> &networks, quint16 port);

// Consult only the user's saved endpoints, under the profile's current TLS policy.
void appendConfiguredServers(QJsonObject &result);

} // namespace deskflow::discovery
