/* This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */

#include "windowsdaemon.h"

#include <Windows.h>
#include <qassert.h>

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QLocalSocket>
#include <QNetworkInterface>
#include <QTextStream>
#include <QtGlobal>

#include "daemon/daemonerrors.h"
#include "dnsutilswindows.h"
#include "leakdetector.h"
#include "logger.h"
#include "platforms/windows/daemon/windowsfirewall.h"
#include "platforms/windows/daemon/windowssplittunnel.h"
#include "windowsfirewall.h"

#include "core/utils/networkUtilities.h"

namespace {
Logger logger("WindowsDaemon");
}

WindowsDaemon::WindowsDaemon() : Daemon(nullptr) {
  MZ_COUNT_CTOR(WindowsDaemon);
  m_firewallManager = WindowsFirewall::create(this);
  Q_ASSERT(m_firewallManager != nullptr);

  m_wgutils = WireguardUtilsWindows::create(m_firewallManager, this);
  m_dnsutils = new DnsUtilsWindows(this);
  m_splitTunnelManager = WindowsSplitTunnel::create(m_firewallManager);

  connect(m_wgutils.get(), &WireguardUtilsWindows::backendFailure, this,
          &WindowsDaemon::monitorBackendFailure);
  connect(this, &WindowsDaemon::activationFailure,
          [this]() { m_firewallManager->disableKillSwitch(); });

  m_forwardSplitTunnelTimer.setInterval(500);
  connect(&m_forwardSplitTunnelTimer, &QTimer::timeout, this, [this]() {
    if (m_forwardOnlyActive && m_splitTunnelManager && m_splitTunnelManager->isRunning()) {
      m_splitTunnelManager->excludeAppsExcept(m_forwardOnlyApps, false);
    }
  });
}

WindowsDaemon::~WindowsDaemon() {
  MZ_COUNT_DTOR(WindowsDaemon);
  logger.debug() << "Daemon released";
}

void WindowsDaemon::prepareActivation(const InterfaceConfig& config, int inetAdapterIndex) {
  // Before creating the interface we need to check which adapter
  // routes to the server endpoint
  if (inetAdapterIndex == 0) {
      auto serveraddr = QHostAddress(config.m_serverIpv4AddrIn);
      m_inetAdapterIndex = NetworkUtilities::AdapterIndexTo(serveraddr);
  } else {
      m_inetAdapterIndex = inetAdapterIndex;
  }
}

void WindowsDaemon::stopSplitTunnel() {
  m_forwardSplitTunnelTimer.stop();
  m_forwardOnlyActive = false;
  m_forwardOnlyApps.clear();
  if (m_splitTunnelManager) {
    m_splitTunnelManager->stop();
  }
}

bool WindowsDaemon::applySplitTunnelRules(const InterfaceConfig& config, int vpnAdapterIndex) {
  if (!m_splitTunnelManager->start(m_inetAdapterIndex, vpnAdapterIndex)) {
    logger.error() << "Failed to start split tunnel";
    emit backendFailure(DaemonError::ERROR_SPLIT_TUNNEL_START_FAILURE);
    return false;
  }
  if (config.m_appSplitTunnelType == 1) {
    if (!m_splitTunnelManager->excludeAppsExcept(config.m_vpnDisabledApps, true)) {
      logger.error() << "Failed to apply split tunnel forward-only rules";
      emit backendFailure(DaemonError::ERROR_SPLIT_TUNNEL_EXCLUDE_FAILURE);
      return false;
    }
    m_forwardOnlyApps = config.m_vpnDisabledApps;
    m_forwardOnlyActive = true;
    m_forwardSplitTunnelTimer.start();
  } else {
    m_forwardSplitTunnelTimer.stop();
    m_forwardOnlyActive = false;
    m_forwardOnlyApps.clear();
    if (!m_splitTunnelManager->excludeApps(config.m_vpnDisabledApps)) {
      logger.error() << "Failed to apply split tunnel app exclusions";
      emit backendFailure(DaemonError::ERROR_SPLIT_TUNNEL_EXCLUDE_FAILURE);
      return false;
    }
  }
  if (!m_splitTunnelManager->isRunning()) {
    logger.error() << "Split tunnel did not reach running state";
    emit backendFailure(DaemonError::ERROR_SPLIT_TUNNEL_START_FAILURE);
    return false;
  }
  return true;
}

void WindowsDaemon::activateSplitTunnel(const InterfaceConfig& config, int vpnAdapterIndex) {
  if (m_splitTunnelManager == nullptr) {
    if (config.m_vpnDisabledApps.length() > 0) {
      logger.error() << "Split tunnel manager is not initialized";
      emit backendFailure(DaemonError::ERROR_SPLIT_TUNNEL_INIT_FAILURE);
    }
    return;
  }

  if (config.m_vpnDisabledApps.length() > 0) {
    applySplitTunnelRules(config, vpnAdapterIndex);
  } else {
    stopSplitTunnel();
  }
}

bool WindowsDaemon::run(Op op, const InterfaceConfig& config) {
  if (!m_splitTunnelManager) {
    if (config.m_vpnDisabledApps.length() > 0) {
      logger.error() << "Split tunnel manager is not initialized";
      emit backendFailure(DaemonError::ERROR_SPLIT_TUNNEL_INIT_FAILURE);
      return false;
    }
    return true;
  }

  if (op == Down || config.m_vpnDisabledApps.isEmpty()) {
    stopSplitTunnel();
    return true;
  }

  return applySplitTunnelRules(config);
}

void WindowsDaemon::monitorBackendFailure() {
  logger.warning() << "Tunnel service is down";

  emit backendFailure();
  deactivate();
}
