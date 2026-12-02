#include "serversUiController.h"

#include <QHostAddress>
#include <QNetworkProxy>
#include <QPointer>
#include <QSharedPointer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>

#include "core/utils/api/apiUtils.h"
#include "core/utils/containerEnum.h"
#include "core/utils/containers/containerUtils.h"
#include "core/utils/protocolEnum.h"
#include "core/models/protocolConfig.h"
#include "core/models/containerConfig.h"
#include "core/models/protocols/awgProtocolConfig.h"
#include "core/utils/constants/protocolConstants.h"

using namespace amnezia;

namespace {
int rowForServerId(const QVector<ServerDescription> &list, const QString &serverId)
{
    if (serverId.isEmpty()) {
        return -1;
    }
    for (int i = 0; i < list.size(); ++i) {
        if (list.at(i).serverId == serverId) {
            return i;
        }
    }
    return -1;
}

bool descriptionsHaveGatewayServers(const QVector<ServerDescription> &list)
{
    for (const auto &d : list) {
        if (d.isServerFromGatewayApi) {
            return true;
        }
    }
    return false;
}

const ServerDescription &emptyServerDescription()
{
    static const ServerDescription s_emptyDescription;
    return s_emptyDescription;
}
} // namespace
ServersUiController::ServersUiController(ServersController* serversController,
                                         SettingsController* settingsController,
                                         ServersModel* serversModel,
                                         ContainersModel* containersModel,
                                         ContainersModel* defaultServerContainersModel,
                                         QObject *parent)
    : QObject(parent),
      m_serversController(serversController),
      m_settingsController(settingsController),
      m_serversModel(serversModel),
      m_containersModel(containersModel),
      m_defaultServerContainersModel(defaultServerContainersModel)
{
}

void ServersUiController::removeServer(const QString &serverId)
{
    if (serverId.isEmpty()) {
        return;
    }
    m_serversController->removeServer(serverId);
    updateModel();
}

void ServersUiController::removeServerAtIndex(int index)
{
    const QString serverId = getServerId(index);
    if (!serverId.isEmpty()) {
        removeServer(serverId);
    }
}

void ServersUiController::setDefaultServerAtIndex(int index)
{
    const QString serverId = getServerId(index);
    if (!serverId.isEmpty()) {
        setDefaultServer(serverId);
    }
}

void ServersUiController::setDefaultContainerAtIndex(int index, int containerIndex)
{
    const QString serverId = getServerId(index);
    if (!serverId.isEmpty()) {
        setDefaultContainer(serverId, containerIndex);
    }
}

void ServersUiController::editServerName(const QString &serverId, const QString &name)
{
    if (serverId.isEmpty()) {
        return;
    }

    if (!m_serversController->renameServer(serverId, name)) {
        emit errorOccurred(tr("Legacy API v1 configs are no longer supported. Remove this server to continue."));
        emit finished(tr("Use the remove action to delete this legacy config."));
        return;
    }
    updateModel();
}

void ServersUiController::setDefaultServer(const QString &serverId)
{
    if (serverId.isEmpty()) {
        return;
    }
    m_serversController->setDefaultServer(serverId);
}

void ServersUiController::setDefaultContainer(const QString &serverId, int containerIndex)
{
    if (serverId.isEmpty()) {
        return;
    }
    auto container = static_cast<DockerContainer>(containerIndex);
    m_serversController->setDefaultContainer(serverId, container);
    updateModel();
}

void ServersUiController::toggleAmneziaDns(bool enabled)
{
    m_settingsController->toggleAmneziaDns(enabled);
    updateModel();
}

void ServersUiController::onDefaultServerChanged(const QString &defaultServerId)
{
    m_serversModel->setDefaultServerId(defaultServerId);
    updateDefaultServerContainersModel();

    emit defaultServerIdChanged(defaultServerId);
}

void ServersUiController::checkServersStatus()
{
    const quint64 generation = ++m_statusCheckGeneration;

    for (const ServerDescription &desc : m_orderedServerDescriptions) {
        const QString serverId = desc.serverId;
        if (serverId.isEmpty()) {
            continue;
        }

        QString host = desc.hostName.trimmed();
        const QMap<DockerContainer, ContainerConfig> containers =
                m_serversController->getServerContainersMap(serverId);

        if (host.isEmpty() && !desc.adEndpoint.isEmpty()) {
            const QUrl endpointUrl(desc.adEndpoint);
            if (!endpointUrl.host().isEmpty()) {
                host = endpointUrl.host().trimmed();
            }
        }

        QList<quint16> ports;
        auto addPort = [&ports](quint16 port) {
            if (port > 0 && !ports.contains(port) && ports.size() < 4) {
                ports.append(port);
            }
        };

        if (desc.selfHostedSshCredentials.port > 0) {
            addPort(static_cast<quint16>(desc.selfHostedSshCredentials.port));
        } else if (desc.hasWriteAccess || !desc.selfHostedSshCredentials.userName.isEmpty()) {
            addPort(22);
        }

        auto inspectContainer = [&host, &addPort](const ContainerConfig &cfg) {
            const Proto proto = cfg.getProtocolType();
            const bool tcpLikely = proto == Proto::Xray
                    || proto == Proto::Socks5Proxy
                    || proto == Proto::MtProxy
                    || proto == Proto::Telemt
                    || proto == Proto::Sftp
                    || cfg.protocolConfig.transportProto().compare(QStringLiteral("tcp"), Qt::CaseInsensitive) == 0;

            if (tcpLikely) {
                bool ok = false;
                const uint parsedPort = cfg.protocolConfig.port().toUInt(&ok);
                if (ok && parsedPort > 0 && parsedPort <= 65535) {
                    addPort(static_cast<quint16>(parsedPort));
                }
            }

            if (cfg.protocolConfig.hasClientConfig()) {
                const QJsonObject clientJson = cfg.protocolConfig.getClientConfigJson();
                if (host.isEmpty()) {
                    const QString jsonHost = clientJson.value(amnezia::configKey::hostName).toString().trimmed();
                    if (!jsonHost.isEmpty()) {
                        host = jsonHost;
                    }
                }
                if (tcpLikely) {
                    const uint jsonPort = clientJson.value(amnezia::configKey::port).toVariant().toUInt();
                    if (jsonPort > 0 && jsonPort <= 65535) {
                        addPort(static_cast<quint16>(jsonPort));
                    }
                }
            }
        };

        if (desc.defaultContainer != DockerContainer::None && containers.contains(desc.defaultContainer)) {
            inspectContainer(containers.value(desc.defaultContainer));
        }
        for (auto it = containers.cbegin(); it != containers.cend(); ++it) {
            if (it.key() != desc.defaultContainer) {
                inspectContainer(it.value());
            }
        }

        if (host.isEmpty()) {
            m_serversModel->setServerStatus(serverId, ServersModel::StatusOffline);
            continue;
        }

        if (QHostAddress(host).isNull()) {
            const qsizetype colonIndex = host.lastIndexOf(':');
            if (colonIndex > 0 && host.indexOf(':') == colonIndex) {
                bool portOk = false;
                const uint parsedPort = host.mid(colonIndex + 1).toUInt(&portOk);
                if (portOk && parsedPort > 0 && parsedPort <= 65535) {
                    addPort(static_cast<quint16>(parsedPort));
                    host = host.left(colonIndex).trimmed();
                }
            }
        }

        if (ports.isEmpty()) {
            addPort(443);
            addPort(22);
            addPort(80);
        }

        m_serversModel->setServerStatus(serverId, ServersModel::StatusChecking);

        auto settled = QSharedPointer<bool>::create(false);
        auto remaining = QSharedPointer<int>::create(ports.size());
        auto sockets = QSharedPointer<QList<QPointer<QTcpSocket>>>::create();
        QPointer<QTimer> timeoutTimer = new QTimer(this);
        timeoutTimer->setSingleShot(true);

        auto finishProbe = [this, generation, serverId, settled, sockets, timeoutTimer](bool online) {
            if (*settled) {
                return;
            }
            *settled = true;

            if (timeoutTimer) {
                timeoutTimer->stop();
                timeoutTimer->deleteLater();
            }
            for (const QPointer<QTcpSocket> &sock : *sockets) {
                if (sock) {
                    sock->disconnect();
                    sock->abort();
                    sock->deleteLater();
                }
            }
            if (m_statusCheckGeneration == generation) {
                m_serversModel->setServerStatus(serverId, online ? ServersModel::StatusOnline : ServersModel::StatusOffline);
            }
        };

        connect(timeoutTimer, &QTimer::timeout, this, [finishProbe]() {
            finishProbe(false);
        });
        timeoutTimer->start(2500);

        for (quint16 port : ports) {
            QPointer<QTcpSocket> socket = new QTcpSocket(this);
            socket->setProxy(QNetworkProxy::NoProxy);
            sockets->append(socket);

            connect(socket, &QTcpSocket::connected, this, [finishProbe]() {
                finishProbe(true);
            });
            connect(socket, &QTcpSocket::errorOccurred, this, [remaining, finishProbe](QAbstractSocket::SocketError) {
                if (--(*remaining) <= 0) {
                    finishProbe(false);
                }
            });

            socket->connectToHost(host, port);
        }
    }
}

void ServersUiController::updateModel()
{
    QVector<ServerDescription> descriptions =
        m_serversController->buildServerDescriptions(m_settingsController->isAmneziaDnsEnabled());

    const QString defaultServerId = m_serversController->getDefaultServerId();
    const bool hadServersFromGatewayBefore = descriptionsHaveGatewayServers(m_orderedServerDescriptions);
    const bool hasServersFromGatewayNow = descriptionsHaveGatewayServers(descriptions);

    m_orderedServerDescriptions = descriptions;

    if (m_orderedServerDescriptions.isEmpty()) {
        if (!m_processedServerId.isEmpty()) {
            setProcessedServerId(QString());
        }
    } else if (!m_processedServerId.isEmpty()) {
        const int row = rowForServerId(m_orderedServerDescriptions, m_processedServerId);
        if (row < 0) {
            setProcessedServerId(QString());
        }
    }

    m_serversModel->updateModel(m_orderedServerDescriptions, defaultServerId);

    if (!m_processedServerId.isEmpty()) {
        if (isServerFromApi(m_processedServerId)) {
            const auto &description = serverDescriptionById(m_processedServerId);
            if (description.isApiV2 && description.isCountrySelectionAvailable
                && !description.apiAvailableCountries.isEmpty()) {
                emit updateApiCountryModel();
            }
        } else {
            updateContainersModel();
        }
    }
    updateDefaultServerContainersModel();

    if (hadServersFromGatewayBefore != hasServersFromGatewayNow) {
        emit hasServersFromGatewayApiChanged();
    }

    emit defaultServerIdChanged(defaultServerId);
}

QString ServersUiController::getDefaultServerId() const
{
    return m_serversController->getDefaultServerId();
}

QString ServersUiController::getDefaultServerName() const
{
    return serverName(getDefaultServerId());
}

QString ServersUiController::getDefaultServerDefaultContainerName() const
{
    const auto &description = serverDescriptionById(getDefaultServerId());
    if (description.serverId.isEmpty()) {
        return QString();
    }
    return ContainerUtils::containerHumanNames().value(description.defaultContainer);
}

QString ServersUiController::getDefaultServerDescriptionCollapsed() const
{
    return serverDescriptionById(getDefaultServerId()).collapsedServerDescription;
}

QString ServersUiController::getDefaultServerImagePathCollapsed() const
{
    const auto &description = serverDescriptionById(getDefaultServerId());
    if (!description.isApiV2) {
        return "";
    }
    const QString flagCode = apiUtils::getCountryFlagCode(description.apiServerCountryCodeL10n, description.apiServerCountryCode);
    if (flagCode.isEmpty()) {
        return "";
    }
    return QString("qrc:/countriesFlags/images/flagKit/%1.svg").arg(flagCode);
}

QString ServersUiController::getDefaultServerDescriptionExpanded() const
{
    return serverDescriptionById(getDefaultServerId()).expandedServerDescription;
}

bool ServersUiController::isDefaultServerDefaultContainerHasSplitTunneling() const
{
    const QString defaultServerId = m_serversController->getDefaultServerId();
    const DockerContainer defaultContainer = m_serversController->getDefaultContainer(defaultServerId);
    const ContainerConfig containerConfig = m_serversController->getContainerConfig(defaultServerId, defaultContainer);
    
    if (defaultContainer == DockerContainer::Awg || defaultContainer == DockerContainer::WireGuard) {
        auto hasSplitTunnelingFromAllowedIps = [](const QStringList& allowedIps, const QString& nativeConfig) -> bool {
            bool hasSplitTunneling = !allowedIps.isEmpty() && !allowedIps.contains("0.0.0.0/0");
            if (!hasSplitTunneling && !nativeConfig.isEmpty()) {
                hasSplitTunneling = nativeConfig.contains("AllowedIPs") 
                    && !nativeConfig.contains("AllowedIPs = 0.0.0.0/0, ::/0");
            }
            return hasSplitTunneling;
        };
        
        if (defaultContainer == DockerContainer::Awg) {
            if (const auto* awgConfig = containerConfig.getAwgProtocolConfig()) {
                if (awgConfig->hasClientConfig()) {
                    return hasSplitTunnelingFromAllowedIps(
                        awgConfig->clientConfig->allowedIps,
                        awgConfig->clientConfig->nativeConfig
                    );
                }
            }
        } else if (defaultContainer == DockerContainer::WireGuard) {
            if (const auto* wgConfig = containerConfig.getWireGuardProtocolConfig()) {
                if (wgConfig->hasClientConfig()) {
                    return hasSplitTunnelingFromAllowedIps(
                        wgConfig->clientConfig->allowedIps,
                        wgConfig->clientConfig->nativeConfig
                    );
                }
            }
        }
        return false;
    } else if (defaultContainer == DockerContainer::OpenVpn) {
        if (const auto* ovpnConfig = containerConfig.getOpenVpnProtocolConfig()) {
            if (ovpnConfig->hasClientConfig()) {
                return !ovpnConfig->clientConfig->nativeConfig.isEmpty() 
                    && !ovpnConfig->clientConfig->nativeConfig.contains("redirect-gateway");
            }
        }
    }
    return false;
}

bool ServersUiController::isDefaultServerFromApi() const
{
    return isServerFromApi(getDefaultServerId());
}

bool ServersUiController::hasServerWithWriteAccess() const
{
    for (const auto &description : m_orderedServerDescriptions) {
        if (description.hasWriteAccess) {
            return true;
        }
    }
    return false;
}

QString ServersUiController::serverName(const QString &serverId) const
{
    return serverDescriptionById(serverId).serverName;
}

QString ServersUiController::serverHostName(const QString &serverId) const
{
    return serverDescriptionById(serverId).hostName;
}

int ServersUiController::serverDefaultContainer(const QString &serverId) const
{
    const auto &description = serverDescriptionById(serverId);
    return description.serverId.isEmpty() ? -1 : static_cast<int>(description.defaultContainer);
}

bool ServersUiController::isServerFromApi(const QString &serverId) const
{
    return serverDescriptionById(serverId).isServerFromGatewayApi;
}

bool ServersUiController::isServerCountrySelectionAvailable(const QString &serverId) const
{
    return serverDescriptionById(serverId).isCountrySelectionAvailable;
}

bool ServersUiController::isServerHasWriteAccess(const QString &serverId) const
{
    return serverDescriptionById(serverId).hasWriteAccess;
}

bool ServersUiController::serverHasInstalledContainers(const QString &serverId) const
{
    return serverDescriptionById(serverId).hasInstalledVpnContainers;
}

QString ServersUiController::serverAdEndpoint(const QString &serverId) const
{
    return serverDescriptionById(serverId).adEndpoint;
}

bool ServersUiController::isServerRenewalAvailable(const QString &serverId) const
{
    return serverDescriptionById(serverId).isRenewalAvailable;
}

bool ServersUiController::isServerSubscriptionExpired(const QString &serverId) const
{
    return serverDescriptionById(serverId).isSubscriptionExpired;
}

bool ServersUiController::isServerSubscriptionExpiringSoon(const QString &serverId) const
{
    return serverDescriptionById(serverId).isSubscriptionExpiringSoon;
}

int ServersUiController::getProcessedContainerIndex() const
{
    return m_processedContainerIndex;
}

void ServersUiController::setProcessedContainerIndex(int index)
{
    if (m_processedContainerIndex != index) {
        m_processedContainerIndex = index;
        m_containersModel->setProcessedContainerIndex(index);
        emit processedContainerIndexChanged(m_processedContainerIndex);
    }
}

QString ServersUiController::getProcessedServerId() const
{
    return m_processedServerId;
}

void ServersUiController::setProcessedServerId(const QString &serverId)
{
    const int newIndex = serverId.isEmpty() ? -1 : serverIndexForId(serverId);
    const QString normalizedServerId = newIndex >= 0 ? serverId : QString();

    if (m_processedServerId != normalizedServerId) {
        m_processedServerId = normalizedServerId;

        if (newIndex >= 0) {
            if (isServerFromApi(m_processedServerId)) {
                const auto &description = serverDescriptionById(m_processedServerId);
                if (description.isApiV2 && description.isCountrySelectionAvailable
                    && !description.apiAvailableCountries.isEmpty()) {
                    emit updateApiCountryModel();
                }
            } else {
                updateContainersModel();
            }
        }

        emit processedServerIdChanged(m_processedServerId);
    }
}

bool ServersUiController::processedServerIsPremium() const
{
    return processedServerDescription().isPremium;
}

bool ServersUiController::isDefaultServerCurrentlyProcessed() const
{
    return m_serversController->getDefaultServerId() == m_processedServerId;
}

bool ServersUiController::serverHasOutdatedAwgContainer(const QString &serverId) const
{
    // The warning suggests reinstalling the container, so it only makes sense
    // for servers the user can administer
    if (!isServerHasWriteAccess(serverId)) {
        return false;
    }

    const QMap<DockerContainer, ContainerConfig> containers = m_serversController->getServerContainersMap(serverId);
    for (DockerContainer container : { DockerContainer::Awg, DockerContainer::Awg2 }) {
        const auto it = containers.constFind(container);
        if (it == containers.cend()) {
            continue;
        }
        if (const auto* awgConfig = it->getAwgProtocolConfig()) {
            if (awgConfig->serverConfig.protocolVersion != protocols::awg::awgV3) {
                return true;
            }
        }
    }
    return false;
}

bool ServersUiController::defaultServerHasOutdatedAwgContainer() const
{
    return serverHasOutdatedAwgContainer(getDefaultServerId());
}

bool ServersUiController::isContainerOutdatedAwg(int containerIndex) const
{
    if (!isProcessedServerHasWriteAccess()) {
        return false;
    }

    DockerContainer container = static_cast<DockerContainer>(containerIndex);
    if (!ContainerUtils::isAwgContainer(container)) {
        return false;
    }

    const QMap<DockerContainer, ContainerConfig> containers = m_serversController->getServerContainersMap(m_processedServerId);
    const auto it = containers.constFind(container);
    if (it == containers.cend()) {
        return false;
    }
    if (const auto* awgConfig = it->getAwgProtocolConfig()) {
        return awgConfig->serverConfig.protocolVersion != protocols::awg::awgV3;
    }
    return false;
}

bool ServersUiController::isProcessedContainerOutdatedAwg() const
{
    return isContainerOutdatedAwg(m_processedContainerIndex);
}

bool ServersUiController::isProcessedServerHasWriteAccess() const
{
    return isServerHasWriteAccess(m_processedServerId);
}

const ServerDescription &ServersUiController::processedServerDescription() const
{
    return serverDescriptionById(m_processedServerId);
}

const ServerDescription &ServersUiController::serverDescriptionById(const QString &serverId) const
{
    for (const auto &description : m_orderedServerDescriptions) {
        if (description.serverId == serverId) {
            return description;
        }
    }
    return emptyServerDescription();
}

bool ServersUiController::hasServersFromGatewayApi() const
{
    return listHasServersFromGatewayApi();
}

bool ServersUiController::isAdVisible() const
{
    const QString defaultServerId = m_serversController->getDefaultServerId();
    if (defaultServerId.isEmpty()) {
        return false;
    }
    for (const auto &description : m_orderedServerDescriptions) {
        if (description.serverId == defaultServerId) {
            return description.isAdVisible;
        }
    }
    return false;
}

QString ServersUiController::adHeader() const
{
    const QString defaultServerId = m_serversController->getDefaultServerId();
    if (defaultServerId.isEmpty()) {
        return QString();
    }
    for (const auto &description : m_orderedServerDescriptions) {
        if (description.serverId == defaultServerId) {
            return description.adHeader;
        }
    }
    return QString();
}

QString ServersUiController::adDescription() const
{
    const QString defaultServerId = m_serversController->getDefaultServerId();
    if (defaultServerId.isEmpty()) {
        return QString();
    }
    for (const auto &description : m_orderedServerDescriptions) {
        if (description.serverId == defaultServerId) {
            return description.adDescription;
        }
    }
    return QString();
}

QString ServersUiController::getServerId(int index) const
{
    if (index < 0 || index >= m_orderedServerDescriptions.size()) {
        return QString();
    }
    return m_orderedServerDescriptions.at(index).serverId;
}

int ServersUiController::getServerIndexById(const QString &serverId) const
{
    return rowForServerId(m_orderedServerDescriptions, serverId);
}

int ServersUiController::getServersCount() const
{
    return m_orderedServerDescriptions.size();
}

void ServersUiController::updateContainersModel()
{
    if (m_processedServerId.isEmpty()) {
        return;
    }
    const QMap<DockerContainer, ContainerConfig> containers =
            m_serversController->getServerContainersMap(m_processedServerId);
    m_containersModel->updateModel(containers);
}

void ServersUiController::updateDefaultServerContainersModel()
{
    const QString defaultServerId = m_serversController->getDefaultServerId();
    if (defaultServerId.isEmpty()) {
        return;
    }
    const QMap<DockerContainer, ContainerConfig> containers =
            m_serversController->getServerContainersMap(defaultServerId);
    m_defaultServerContainersModel->updateModel(containers);
}

QStringList ServersUiController::getAllInstalledServicesName(int serverIndex) const
{
    QStringList servicesName;
    const QString serverId = getServerId(serverIndex);
    const QMap<DockerContainer, ContainerConfig> containers = m_serversController->getServerContainersMap(serverId);

    for (auto it = containers.begin(); it != containers.end(); ++it) {
        DockerContainer container = it.key();
        if (ContainerUtils::containerService(container) == ServiceType::Other) {
            if (container == DockerContainer::Dns) {
                servicesName.append("DNS");
            } else if (container == DockerContainer::Sftp) {
                servicesName.append("SFTP");
            } else if (container == DockerContainer::TorWebSite) {
                servicesName.append("TOR");
            } else if (container == DockerContainer::Socks5Proxy) {
                servicesName.append("SOCKS5");
            } else if (container == DockerContainer::MtProxy) {
                servicesName.append("MTProxy");
            } else if (container == DockerContainer::Telemt) {
                servicesName.append("Telemt");
            } else if (container == DockerContainer::TProxy) {
                servicesName.append("TProxy");
            }
        }
    }
    servicesName.sort();
    return servicesName;
}

int ServersUiController::serverIndexForId(const QString &serverId) const
{
    return rowForServerId(m_orderedServerDescriptions, serverId);
}

bool ServersUiController::listHasServersFromGatewayApi() const
{
    return descriptionsHaveGatewayServers(m_orderedServerDescriptions);
}

