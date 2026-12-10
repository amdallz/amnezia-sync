#include "accountController.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDesktopServices>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QMetaObject>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRandomGenerator>
#include <QTcpSocket>
#include <QUrl>
#include <QUrlQuery>
#include <QtConcurrent>

#include "core/controllers/settingsController.h"
#include "core/models/selfhosted/selfHostedAdminServerConfig.h"
#include "core/models/selfhosted/selfHostedUserServerConfig.h"
#include "core/repositories/secureAppSettingsRepository.h"
#include "core/repositories/secureServersRepository.h"
#include "core/utils/errorCodes.h"
#include "core/utils/errorStrings.h"
#include "core/utils/selfhosted/sshSession.h"

namespace {
const QString gdriveMarkerUrl = QStringLiteral("gdrive://");
const QString vdsUrlPrefix = QStringLiteral("vds://");
const QString gdriveAboutUrl = QStringLiteral("https://www.googleapis.com/drive/v3/about?fields=user");
const QString gdriveFilesListUrl = QStringLiteral("https://www.googleapis.com/drive/v3/files?spaces=appDataFolder&q=name%3D'amnezia_sync.json'&fields=files(id,name,modifiedTime)");
const QString gdriveSyncFileName = QStringLiteral("amnezia_sync.json");
const QString googleAuthEndpoint = QStringLiteral("https://accounts.google.com/o/oauth2/v2/auth");
const QString googleTokenEndpoint = QStringLiteral("https://oauth2.googleapis.com/token");
const QString googleDriveScope = QStringLiteral("https://www.googleapis.com/auth/drive.appdata https://www.googleapis.com/auth/userinfo.email");

amnezia::ServerCredentials parseVdsHostInput(const QString &hostInput, const QString &userName, const QString &secretData)
{
    amnezia::ServerCredentials creds;
    creds.userName = userName.trimmed();
    creds.secretData = secretData;
    creds.port = 22;

    QString trimmed = hostInput.trimmed();
    if (trimmed.startsWith('[')) {
        int closeIdx = trimmed.indexOf(']');
        if (closeIdx > 1) {
            creds.hostName = trimmed.mid(1, closeIdx - 1);
            if (closeIdx + 1 < trimmed.size() && trimmed.at(closeIdx + 1) == ':') {
                int p = trimmed.mid(closeIdx + 2).toInt();
                if (p > 0 && p <= 65535) {
                    creds.port = p;
                }
            }
            return creds;
        }
    }

    int colonCount = trimmed.count(':');
    if (colonCount == 1) {
        int idx = trimmed.indexOf(':');
        creds.hostName = trimmed.left(idx).trimmed();
        int p = trimmed.mid(idx + 1).trimmed().toInt();
        if (p > 0 && p <= 65535) {
            creds.port = p;
        }
    } else {
        creds.hostName = trimmed;
    }
    return creds;
}

amnezia::ServerCredentials parseStoredVdsUrl(const QString &serverUrl, const QString &email, const QString &token)
{
    QString hostPort = serverUrl;
    if (hostPort.startsWith(vdsUrlPrefix)) {
        hostPort = hostPort.mid(vdsUrlPrefix.size());
    }
    QString user = email;
    int atIdx = email.indexOf('@');
    if (atIdx > 0) {
        user = email.left(atIdx);
    }
    return parseVdsHostInput(hostPort, user, token);
}

QJsonArray extractServersArray(const QJsonObject &obj)
{
    QJsonValue val = obj.value(QStringLiteral("Servers/serversList"));
    if (val.isArray()) {
        return val.toArray();
    }
    if (val.isString()) {
        QJsonDocument doc = QJsonDocument::fromJson(val.toString().toUtf8());
        if (doc.isArray()) {
            return doc.array();
        }
    }
    return QJsonArray();
}

QByteArray mergeAppConfigs(const QByteArray &localData, const QByteArray &remoteData)
{
    QJsonObject localObj = QJsonDocument::fromJson(localData).object();
    QJsonObject remoteObj = QJsonDocument::fromJson(remoteData).object();
    if (remoteObj.isEmpty()) {
        return localData;
    }
    if (localObj.isEmpty()) {
        return remoteData;
    }

    QJsonArray localServers = extractServersArray(localObj);
    QJsonArray remoteServers = extractServersArray(remoteObj);
    if (localServers.isEmpty()) {
        return remoteData;
    }
    if (remoteServers.isEmpty()) {
        return localData;
    }

    QJsonObject merged = remoteObj;
    for (auto it = localObj.constBegin(); it != localObj.constEnd(); ++it) {
        if (it.key() != QStringLiteral("Servers/serversList")) {
            merged.insert(it.key(), it.value());
        }
    }

    QMap<QString, QJsonObject> byKey;
    QStringList order;
    const auto insertServers = [&byKey, &order](const QJsonArray &arr) {
        for (const QJsonValue &v : arr) {
            if (!v.isObject()) {
                continue;
            }
            QJsonObject s = v.toObject();
            QString key = s.value(QStringLiteral("hostName")).toString()
                          + QStringLiteral(":") + QString::number(s.value(QStringLiteral("port")).toInt())
                          + QStringLiteral(":") + s.value(QStringLiteral("description")).toString();
            if (!byKey.contains(key)) {
                order.append(key);
            }
            byKey.insert(key, s);
        }
    };

    insertServers(remoteServers);
    insertServers(localServers);

    QJsonArray combined;
    for (const QString &k : order) {
        combined.append(byKey.value(k));
    }

    if (localObj.value(QStringLiteral("Servers/serversList")).isString()
        && !remoteObj.value(QStringLiteral("Servers/serversList")).isArray()) {
        merged.insert(QStringLiteral("Servers/serversList"), QString::fromUtf8(QJsonDocument(combined).toJson(QJsonDocument::Compact)));
    } else {
        merged.insert(QStringLiteral("Servers/serversList"), combined);
    }

    return QJsonDocument(merged).toJson();
}

QByteArray generateRandomBase64Url(int byteCount)
{
    QByteArray raw(byteCount, 0);
    for (int i = 0; i < byteCount; i += 4) {
        quint32 val = QRandomGenerator::global()->generate();
        int chunk = qMin(4, byteCount - i);
        for (int j = 0; j < chunk; ++j) {
            raw[i + j] = static_cast<char>((val >> (j * 8)) & 0xFF);
        }
    }
    return raw.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
}

bool isTcpHostReachable(const amnezia::ServerCredentials &creds, int timeoutMs = 2000)
{
    if (!creds.isValid()) {
        return false;
    }
    QTcpSocket sock;
    sock.setProxy(QNetworkProxy::NoProxy);
    const quint16 port = static_cast<quint16>(creds.port > 0 ? creds.port : 22);
    sock.connectToHost(creds.hostName, port);
    const bool connected = sock.waitForConnected(timeoutMs);
    sock.abort();
    return connected;
}
}

AccountController::AccountController(SecureServersRepository *serversRepository,
                                   SecureAppSettingsRepository *appSettingsRepository,
                                   SettingsController *settingsController,
                                   QObject *parent)
    : QObject(parent),
      m_serversRepository(serversRepository),
      m_appSettingsRepository(appSettingsRepository),
      m_settingsController(settingsController),
      m_networkManager(new QNetworkAccessManager(this))
{
    m_isLoggedIn = m_appSettingsRepository->isAccountLoggedIn();
    m_email = m_appSettingsRepository->accountEmail();
    m_token = m_appSettingsRepository->accountToken();
    m_refreshToken = m_appSettingsRepository->accountRefreshToken();
    m_oauthClientId = m_appSettingsRepository->accountOAuthClientId();
    m_oauthClientSecret = m_appSettingsRepository->accountOAuthClientSecret();
    m_serverUrl = m_appSettingsRepository->accountServerUrl();
    m_lastSyncTime = m_appSettingsRepository->accountLastSyncTime();
    m_autoEnableVdsSync = m_appSettingsRepository->accountAutoEnableVdsSync();

    if (m_serversRepository) {
        connect(m_serversRepository, &SecureServersRepository::serverAdded, this, &AccountController::configuredVdsChanged);
        connect(m_serversRepository, &SecureServersRepository::serverEdited, this, &AccountController::configuredVdsChanged);
        connect(m_serversRepository, &SecureServersRepository::serverRemoved, this, &AccountController::configuredVdsChanged);
    }
}

bool AccountController::isLoggedIn() const
{
    return m_isLoggedIn;
}

QString AccountController::email() const
{
    return m_email;
}

QString AccountController::token() const
{
    return m_token;
}

QString AccountController::serverUrl() const
{
    return m_serverUrl;
}

QString AccountController::lastSyncTime() const
{
    return m_lastSyncTime;
}

bool AccountController::isSyncing() const
{
    return m_isSyncing;
}

QString AccountController::statusMessage() const
{
    return m_statusMessage;
}

bool AccountController::isGoogleDrive() const
{
    return m_serverUrl == gdriveMarkerUrl;
}

bool AccountController::isVdsSync() const
{
    return m_serverUrl.startsWith(vdsUrlPrefix);
}

bool AccountController::autoEnableVdsSync() const
{
    return m_autoEnableVdsSync;
}

void AccountController::setAutoEnableVdsSync(bool enabled)
{
    if (m_autoEnableVdsSync != enabled) {
        m_autoEnableVdsSync = enabled;
        m_appSettingsRepository->setAccountAutoEnableVdsSync(enabled);
        emit autoEnableVdsSyncChanged();
    }
}

bool AccountController::hasConfiguredVds() const
{
    if (!m_serversRepository) {
        return false;
    }
    for (const QString &serverId : m_serversRepository->orderedServerIds()) {
        auto cfg = m_serversRepository->selfHostedAdminConfig(serverId);
        if (cfg.has_value() && cfg->hasCredentials()) {
            return true;
        }
    }
    return false;
}

QString AccountController::configuredVdsLabel() const
{
    if (!m_serversRepository) {
        return QString();
    }
    for (const QString &serverId : m_serversRepository->orderedServerIds()) {
        auto cfg = m_serversRepository->selfHostedAdminConfig(serverId);
        if (cfg.has_value() && cfg->hasCredentials()) {
            int port = cfg->port > 0 ? cfg->port : 22;
            QString name = !cfg->displayName.isEmpty() ? cfg->displayName : cfg->description;
            if (name.isEmpty()) {
                name = cfg->hostName;
            }
            return QStringLiteral("%1 (%2:%3)").arg(name, cfg->hostName, QString::number(port));
        }
    }
    return QString();
}

QString AccountController::oauthClientId() const
{
    return m_oauthClientId;
}

QString AccountController::oauthClientSecret() const
{
    return m_oauthClientSecret;
}

bool AccountController::hasRefreshToken() const
{
    return !m_refreshToken.isEmpty();
}

bool AccountController::isWaitingBrowserAuth() const
{
    return m_isWaitingBrowserAuth;
}

void AccountController::setLoggedIn(bool loggedIn)
{
    if (m_isLoggedIn != loggedIn) {
        m_isLoggedIn = loggedIn;
        m_appSettingsRepository->setAccountLoggedIn(loggedIn);
        emit loginStateChanged();
    }
}

void AccountController::setEmail(const QString &email)
{
    if (m_email != email) {
        m_email = email;
        m_appSettingsRepository->setAccountEmail(email);
        emit loginStateChanged();
    }
}

void AccountController::setToken(const QString &token)
{
    if (m_token != token) {
        m_token = token;
        m_appSettingsRepository->setAccountToken(token);
    }
}

void AccountController::setRefreshToken(const QString &refreshToken)
{
    if (m_refreshToken != refreshToken) {
        m_refreshToken = refreshToken;
        m_appSettingsRepository->setAccountRefreshToken(refreshToken);
        emit oauthConfigChanged();
    }
}

void AccountController::setOAuthClientId(const QString &clientId)
{
    if (m_oauthClientId != clientId) {
        m_oauthClientId = clientId;
        m_appSettingsRepository->setAccountOAuthClientId(clientId);
        emit oauthConfigChanged();
    }
}

void AccountController::setOAuthClientSecret(const QString &clientSecret)
{
    if (m_oauthClientSecret != clientSecret) {
        m_oauthClientSecret = clientSecret;
        m_appSettingsRepository->setAccountOAuthClientSecret(clientSecret);
        emit oauthConfigChanged();
    }
}

void AccountController::setServerUrl(const QString &url)
{
    if (m_serverUrl != url) {
        m_serverUrl = url;
        m_appSettingsRepository->setAccountServerUrl(url);
        emit serverUrlChanged();
        emit loginStateChanged();
    }
}

void AccountController::setLastSyncTime(const QString &time)
{
    if (m_lastSyncTime != time) {
        m_lastSyncTime = time;
        m_appSettingsRepository->setAccountLastSyncTime(time);
        emit syncStateChanged();
    }
}

void AccountController::setSyncing(bool syncing)
{
    if (m_isSyncing != syncing) {
        m_isSyncing = syncing;
        emit syncStateChanged();
    }
}

void AccountController::setWaitingBrowserAuth(bool waiting)
{
    if (m_isWaitingBrowserAuth != waiting) {
        m_isWaitingBrowserAuth = waiting;
        emit browserAuthStateChanged();
    }
}

void AccountController::setStatusMessage(const QString &msg)
{
    if (m_statusMessage != msg) {
        m_statusMessage = msg;
        emit statusMessageChanged();
    }
}

void AccountController::login(const QString &email, const QString &password, const QString &serverUrl)
{
    QString trimmedEmail = email.trimmed();
    if (trimmedEmail.isEmpty() || password.isEmpty()) {
        emit loginFailed(tr("Email and password cannot be empty"));
        return;
    }

    QString targetUrl = serverUrl.trimmed();
    while (targetUrl.endsWith('/')) {
        targetUrl.chop(1);
    }
    if (targetUrl.isEmpty()) {
        targetUrl = m_serverUrl;
        if (targetUrl == gdriveMarkerUrl) {
            targetUrl.clear();
        }
    }

    QUrl parsedUrl = QUrl::fromUserInput(targetUrl);
    if (targetUrl.isEmpty() || !parsedUrl.isValid() || (parsedUrl.scheme() != QStringLiteral("http") && parsedUrl.scheme() != QStringLiteral("https"))) {
        QString errMsg = tr("Enter a valid Sync Server URL (http:// or https://)");
        setStatusMessage(errMsg);
        emit loginFailed(errMsg);
        return;
    }

    setServerUrl(parsedUrl.toString(QUrl::StripTrailingSlash));
    setSyncing(true);
    setStatusMessage(tr("Authenticating..."));

    QUrl url(m_serverUrl + "/api/v1/auth/login");
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");

    QJsonObject payload;
    payload["email"] = trimmedEmail;
    payload["password"] = password;

    QNetworkReply *reply = m_networkManager->post(request, QJsonDocument(payload).toJson());
    connect(reply, &QNetworkReply::finished, this, [this, reply, trimmedEmail]() {
        reply->deleteLater();
        setSyncing(false);

        if (reply->error() == QNetworkReply::NoError) {
            QByteArray response = reply->readAll();
            QJsonObject json = QJsonDocument::fromJson(response).object();
            QString token = json.value("token").toString();
            if (token.isEmpty()) {
                QString errMsg = tr("Invalid server response: missing authentication token");
                setStatusMessage(errMsg);
                emit loginFailed(errMsg);
                return;
            }
            setRefreshToken("");
            setToken(token);
            setEmail(trimmedEmail);
            setLoggedIn(true);
            setStatusMessage(tr("Logged in successfully"));
            emit loginSucceeded();
            sync();
        } else {
            QByteArray response = reply->readAll();
            QJsonObject errObj = QJsonDocument::fromJson(response).object();
            QString errMsg = errObj.value("error").toString();
            if (errMsg.isEmpty()) {
                errMsg = reply->errorString();
            }
            setStatusMessage(errMsg);
            emit loginFailed(errMsg);
        }
    });
}

void AccountController::loginVds(const QString &hostInput, const QString &username, const QString &secretData, const QString &serverName)
{
    ServerCredentials creds = parseVdsHostInput(hostInput, username, secretData);
    if (!creds.isValid()) {
        QString errMsg = tr("Enter VDS IP address, SSH username and password or private key");
        setStatusMessage(errMsg);
        emit loginFailed(errMsg);
        return;
    }

    QString trimmedName = serverName.trimmed();
    setSyncing(true);
    setStatusMessage(tr("Connecting to VDS over SSH..."));

    QPointer<AccountController> self(this);
    auto future = QtConcurrent::run([self, creds, trimmedName]() {
        SshSession ssh;
        ErrorCode err = ErrorCode::NoError;
        ssh.checkSshConnection(creds, err);

        if (!self) {
            return;
        }
        QMetaObject::invokeMethod(self.data(), [self, creds, trimmedName, err]() {
            if (!self) {
                return;
            }
            self->setSyncing(false);
            if (err == ErrorCode::NoError) {
                QString serverId = self->ensureVdsServerInRepository(creds, trimmedName);
                self->configureVdsFromServer(creds);
                if (!serverId.isEmpty() && self->m_serversRepository) {
                    auto cfg = self->m_serversRepository->selfHostedAdminConfig(serverId);
                    if (cfg.has_value() && !cfg->hasContainers()) {
                        emit self->vdsNeedsContainerScan(serverId);
                    }
                }
            } else {
                QString errMsg = errorString(err);
                if (errMsg.isEmpty()) {
                    errMsg = tr("SSH connection failed");
                }
                self->setStatusMessage(errMsg);
                emit self->loginFailed(errMsg);
            }
        }, Qt::QueuedConnection);
    });
    Q_UNUSED(future);
}

QString AccountController::ensureVdsServerInRepository(const ServerCredentials &credentials, const QString &serverName)
{
    if (!m_serversRepository || !credentials.isValid()) {
        return QString();
    }

    int targetPort = credentials.port > 0 ? credentials.port : 22;
    for (const QString &serverId : m_serversRepository->orderedServerIds()) {
        auto cfg = m_serversRepository->selfHostedAdminConfig(serverId);
        if (!cfg.has_value()) {
            continue;
        }
        int cfgPort = cfg->port > 0 ? cfg->port : 22;
        if (cfg->hostName == credentials.hostName && cfgPort == targetPort) {
            if (cfg->userName != credentials.userName || cfg->password != credentials.secretData) {
                SelfHostedAdminServerConfig updated = *cfg;
                updated.userName = credentials.userName;
                updated.password = credentials.secretData;
                updated.port = targetPort;
                if (!serverName.isEmpty()) {
                    updated.description = serverName;
                    updated.displayName = serverName;
                }
                m_isRestoring = true;
                m_serversRepository->editServer(serverId, updated.toJson(), serverConfigUtils::ConfigType::SelfHostedAdmin);
                m_isRestoring = false;
            }
            return serverId;
        }
    }

    for (const QString &serverId : m_serversRepository->orderedServerIds()) {
        auto userCfg = m_serversRepository->selfHostedUserConfig(serverId);
        if (!userCfg.has_value()) {
            continue;
        }
        if (userCfg->hostName == credentials.hostName) {
            SelfHostedAdminServerConfig upgraded;
            upgraded.hostName = userCfg->hostName;
            upgraded.userName = credentials.userName;
            upgraded.password = credentials.secretData;
            upgraded.port = targetPort;
            upgraded.description = !serverName.isEmpty() ? serverName : userCfg->description;
            upgraded.displayName = !serverName.isEmpty() ? serverName : userCfg->displayName;
            upgraded.containers = userCfg->containers;
            upgraded.defaultContainer = userCfg->defaultContainer;
            upgraded.dns1 = userCfg->dns1;
            upgraded.dns2 = userCfg->dns2;

            m_isRestoring = true;
            m_serversRepository->editServer(serverId, upgraded.toJson(), serverConfigUtils::ConfigType::SelfHostedAdmin);
            m_isRestoring = false;

            emit configuredVdsChanged();
            emit settingsRestoredFromSync();
            return serverId;
        }
    }

    SelfHostedAdminServerConfig serverConfig;
    serverConfig.hostName = credentials.hostName;
    serverConfig.userName = credentials.userName;
    serverConfig.password = credentials.secretData;
    serverConfig.port = targetPort;
    serverConfig.description = serverName.isEmpty() ? m_serversRepository->nextAvailableServerName() : serverName;
    serverConfig.displayName = serverConfig.description.isEmpty() ? serverConfig.hostName : serverConfig.description;
    serverConfig.defaultContainer = DockerContainer::None;

    m_isRestoring = true;
    QString addedId = m_serversRepository->addServer(QString(), serverConfig.toJson(), serverConfigUtils::ConfigType::SelfHostedAdmin);
    if (m_serversRepository->defaultServerId().isEmpty() && !addedId.isEmpty()) {
        m_serversRepository->setDefaultServer(addedId);
    }
    m_isRestoring = false;

    emit configuredVdsChanged();
    emit settingsRestoredFromSync();
    return addedId;
}

QList<ServerCredentials> AccountController::collectAllVdsCredentials(const ServerCredentials &primary) const
{
    QList<ServerCredentials> list;
    auto appendUnique = [&list](const ServerCredentials &c) {
        if (!c.isValid()) {
            return;
        }
        const int cPort = c.port > 0 ? c.port : 22;
        for (const ServerCredentials &existing : list) {
            const int ePort = existing.port > 0 ? existing.port : 22;
            if (existing.hostName == c.hostName && ePort == cPort) {
                return;
            }
        }
        list.append(c);
    };

    appendUnique(primary);
    if (!m_serversRepository) {
        return list;
    }

    const QString defaultServerId = m_serversRepository->defaultServerId();
    if (!defaultServerId.isEmpty()) {
        auto defCfg = m_serversRepository->selfHostedAdminConfig(defaultServerId);
        if (defCfg.has_value() && defCfg->hasCredentials()) {
            appendUnique(defCfg->credentials());
        }
    }

    for (const QString &serverId : m_serversRepository->orderedServerIds()) {
        auto cfg = m_serversRepository->selfHostedAdminConfig(serverId);
        if (cfg.has_value() && cfg->hasCredentials()) {
            appendUnique(cfg->credentials());
        }
    }
    return list;
}

void AccountController::configureVdsFromServer(const ServerCredentials &credentials)
{
    if (!credentials.isValid()) {
        return;
    }
    int port = credentials.port > 0 ? credentials.port : 22;
    QString vdsUrl = QStringLiteral("%1%2:%3").arg(vdsUrlPrefix, credentials.hostName, QString::number(port));
    QString accountLabel = QStringLiteral("%1@%2:%3").arg(credentials.userName, credentials.hostName, QString::number(port));

    setRefreshToken("");
    setServerUrl(vdsUrl);
    setToken(credentials.secretData);
    setEmail(accountLabel);
    setLoggedIn(true);
    setStatusMessage(tr("Connected to VDS (%1)").arg(credentials.hostName));
    emit loginSucceeded();
    syncVds(false);
}

void AccountController::connectConfiguredVds()
{
    if (!m_serversRepository) {
        return;
    }
    const QString defaultServerId = m_serversRepository->defaultServerId();
    if (!defaultServerId.isEmpty()) {
        auto defCfg = m_serversRepository->selfHostedAdminConfig(defaultServerId);
        if (defCfg.has_value() && defCfg->hasCredentials()) {
            configureVdsFromServer(defCfg->credentials());
            return;
        }
    }
    for (const QString &serverId : m_serversRepository->orderedServerIds()) {
        auto cfg = m_serversRepository->selfHostedAdminConfig(serverId);
        if (cfg.has_value() && cfg->hasCredentials()) {
            configureVdsFromServer(cfg->credentials());
            return;
        }
    }
    emit loginFailed(tr("No self-hosted VDS with SSH credentials found"));
}

void AccountController::connectVdsById(const QString &serverId)
{
    if (!m_serversRepository) {
        return;
    }
    auto cfg = m_serversRepository->selfHostedAdminConfig(serverId);
    if (cfg.has_value() && cfg->hasCredentials()) {
        configureVdsFromServer(cfg->credentials());
        return;
    }
    emit loginFailed(tr("Selected server has no SSH credentials"));
}

bool AccountController::isVdsHostActive(const QString &hostName) const
{
    if (!isLoggedIn() || !isVdsSync() || hostName.isEmpty()) {
        return false;
    }
    ServerCredentials active = parseStoredVdsUrl(m_serverUrl, m_email, m_token);
    return active.hostName == hostName;
}

void AccountController::loginGoogleDrive(const QString &email, const QString &accessToken)
{
    QString trimmedEmail = email.trimmed();
    QString trimmedToken = accessToken.trimmed();
    if (trimmedToken.isEmpty()) {
        QString errMsg = tr("Google OAuth2 access token cannot be empty");
        setStatusMessage(errMsg);
        emit loginFailed(errMsg);
        return;
    }

    setSyncing(true);
    setStatusMessage(tr("Verifying Google Drive token..."));

    QNetworkRequest request{ QUrl(gdriveAboutUrl) };
    request.setRawHeader("Authorization", QString("Bearer %1").arg(trimmedToken).toUtf8());

    QNetworkReply *reply = m_networkManager->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, trimmedEmail, trimmedToken]() {
        reply->deleteLater();
        setSyncing(false);

        if (reply->error() == QNetworkReply::NoError) {
            QJsonObject json = QJsonDocument::fromJson(reply->readAll()).object();
            QString verifiedEmail = json.value("user").toObject().value("emailAddress").toString();
            if (verifiedEmail.isEmpty()) {
                verifiedEmail = trimmedEmail;
            }
            if (verifiedEmail.isEmpty()) {
                verifiedEmail = tr("Google Drive Account");
            }
            m_refreshAttempted = false;
            setServerUrl(gdriveMarkerUrl);
            setToken(trimmedToken);
            setEmail(verifiedEmail);
            setLoggedIn(true);
            setStatusMessage(tr("Connected to Google Drive"));
            emit loginSucceeded();
            sync();
        } else {
            QJsonObject errObj = QJsonDocument::fromJson(reply->readAll()).object();
            QString errMsg = errObj.value("error").toObject().value("message").toString();
            if (errMsg.isEmpty()) {
                errMsg = reply->errorString();
            }
            setStatusMessage(errMsg);
            emit loginFailed(errMsg);
        }
    });
}

void AccountController::startGoogleOAuth(const QString &clientId, const QString &clientSecret)
{
    QString trimmedClientId = clientId.trimmed();
    QString trimmedSecret = clientSecret.trimmed();
    if (trimmedClientId.isEmpty()) {
        QString errMsg = tr("Enter your Google OAuth Client ID");
        setStatusMessage(errMsg);
        emit loginFailed(errMsg);
        return;
    }

    cancelGoogleOAuth();

    setOAuthClientId(trimmedClientId);
    setOAuthClientSecret(trimmedSecret);

    m_oauthServer = new QTcpServer(this);
    if (!m_oauthServer->listen(QHostAddress::LocalHost, 0)) {
        QString errMsg = tr("Unable to start local OAuth callback listener: %1").arg(m_oauthServer->errorString());
        m_oauthServer->deleteLater();
        m_oauthServer = nullptr;
        setStatusMessage(errMsg);
        emit loginFailed(errMsg);
        return;
    }

    m_oauthRedirectUri = QString("http://127.0.0.1:%1/callback").arg(m_oauthServer->serverPort());
    m_oauthState = QString::fromLatin1(generateRandomBase64Url(24));
    m_oauthCodeVerifier = QString::fromLatin1(generateRandomBase64Url(48));

    QByteArray challengeHash = QCryptographicHash::hash(m_oauthCodeVerifier.toLatin1(), QCryptographicHash::Sha256);
    QString codeChallenge = QString::fromLatin1(challengeHash.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));

    connect(m_oauthServer, &QTcpServer::newConnection, this, [this]() {
        while (m_oauthServer && m_oauthServer->hasPendingConnections()) {
            QTcpSocket *socket = m_oauthServer->nextPendingConnection();
            QSharedPointer<QByteArray> buffer = QSharedPointer<QByteArray>::create();
            connect(socket, &QTcpSocket::readyRead, this, [this, socket, buffer]() {
                buffer->append(socket->readAll());
                int headerEnd = buffer->indexOf("\r\n\r\n");
                if (headerEnd < 0) {
                    return;
                }

                QByteArray firstLine = buffer->left(buffer->indexOf("\r\n"));
                QList<QByteArray> parts = firstLine.split(' ');
                if (parts.size() < 2) {
                    socket->disconnectFromHost();
                    return;
                }

                QUrl reqUrl(QString("http://127.0.0.1") + QString::fromUtf8(parts.at(1)));
                if (reqUrl.path() == QStringLiteral("/favicon.ico")) {
                    socket->write("HTTP/1.1 404 Not Found\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
                    socket->disconnectFromHost();
                    return;
                }

                QUrlQuery query(reqUrl.query());
                QString authError = query.queryItemValue("error");
                QString authCode = query.queryItemValue("code");
                QString authState = query.queryItemValue("state");

                bool ok = authError.isEmpty() && !authCode.isEmpty() && authState == m_oauthState;
                QByteArray htmlBody = ok
                    ? QByteArray("<html><body style='font-family:sans-serif;text-align:center;padding:48px;background:#101012;color:#ffffff'>"
                                 "<h2>Google Authorization Complete</h2>"
                                 "<p>You can close this browser tab and return to AmneziaVPN.</p></body></html>")
                    : QByteArray("<html><body style='font-family:sans-serif;text-align:center;padding:48px;background:#101012;color:#ff6b6b'>"
                                 "<h2>Google Authorization Failed</h2>"
                                 "<p>Please return to AmneziaVPN and try again.</p></body></html>");

                QByteArray httpResp = "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nConnection: close\r\nContent-Length: "
                                    + QByteArray::number(htmlBody.size()) + "\r\n\r\n" + htmlBody;
                socket->write(httpResp);
                socket->flush();
                socket->disconnectFromHost();

                if (m_oauthServer) {
                    m_oauthServer->close();
                    m_oauthServer->deleteLater();
                    m_oauthServer = nullptr;
                }
                setWaitingBrowserAuth(false);

                if (ok) {
                    exchangeGoogleAuthCode(authCode, m_oauthRedirectUri);
                } else {
                    setSyncing(false);
                    QString errMsg = authError.isEmpty() ? tr("Invalid OAuth response state") : tr("Google OAuth error: %1").arg(authError);
                    setStatusMessage(errMsg);
                    emit loginFailed(errMsg);
                }
            });
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        }
    });

    QUrl authUrl(googleAuthEndpoint);
    QUrlQuery params;
    params.addQueryItem("client_id", trimmedClientId);
    params.addQueryItem("redirect_uri", m_oauthRedirectUri);
    params.addQueryItem("response_type", "code");
    params.addQueryItem("scope", googleDriveScope);
    params.addQueryItem("code_challenge", codeChallenge);
    params.addQueryItem("code_challenge_method", "S256");
    params.addQueryItem("state", m_oauthState);
    params.addQueryItem("access_type", "offline");
    params.addQueryItem("prompt", "consent");
    authUrl.setQuery(params);

    setWaitingBrowserAuth(true);
    setSyncing(true);
    setStatusMessage(tr("Waiting for Google sign-in in browser..."));

    if (!QDesktopServices::openUrl(authUrl)) {
        cancelGoogleOAuth();
        QString errMsg = tr("Failed to open browser for Google sign-in");
        setStatusMessage(errMsg);
        emit loginFailed(errMsg);
    }
}

void AccountController::cancelGoogleOAuth()
{
    if (m_oauthServer) {
        m_oauthServer->close();
        m_oauthServer->deleteLater();
        m_oauthServer = nullptr;
    }
    if (m_isWaitingBrowserAuth) {
        setWaitingBrowserAuth(false);
        setSyncing(false);
        setStatusMessage(tr("Google sign-in cancelled"));
    }
}

void AccountController::exchangeGoogleAuthCode(const QString &code, const QString &redirectUri)
{
    setSyncing(true);
    setStatusMessage(tr("Exchanging authorization code..."));

    QUrlQuery postData;
    postData.addQueryItem("code", code);
    postData.addQueryItem("client_id", m_oauthClientId);
    if (!m_oauthClientSecret.isEmpty()) {
        postData.addQueryItem("client_secret", m_oauthClientSecret);
    }
    postData.addQueryItem("redirect_uri", redirectUri);
    postData.addQueryItem("grant_type", "authorization_code");
    postData.addQueryItem("code_verifier", m_oauthCodeVerifier);

    QNetworkRequest request{ QUrl(googleTokenEndpoint) };
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded");

    QNetworkReply *reply = m_networkManager->post(request, postData.toString(QUrl::FullyEncoded).toUtf8());
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();

        if (reply->error() == QNetworkReply::NoError) {
            QJsonObject json = QJsonDocument::fromJson(reply->readAll()).object();
            QString accessToken = json.value("access_token").toString();
            QString refreshToken = json.value("refresh_token").toString();
            if (accessToken.isEmpty()) {
                setSyncing(false);
                QString errMsg = tr("Google token response missing access_token");
                setStatusMessage(errMsg);
                emit loginFailed(errMsg);
                return;
            }
            if (!refreshToken.isEmpty()) {
                setRefreshToken(refreshToken);
            }
            setSyncing(false);
            loginGoogleDrive(QString(), accessToken);
        } else {
            QJsonObject errObj = QJsonDocument::fromJson(reply->readAll()).object();
            QString errMsg = errObj.value("error_description").toString();
            if (errMsg.isEmpty()) {
                errMsg = errObj.value("error").toString();
            }
            if (errMsg.isEmpty()) {
                errMsg = reply->errorString();
            }
            setSyncing(false);
            setStatusMessage(errMsg);
            emit loginFailed(errMsg);
        }
    });
}

void AccountController::refreshGoogleAccessToken()
{
    setStatusMessage(tr("Refreshing Google Drive session..."));

    QUrlQuery postData;
    postData.addQueryItem("refresh_token", m_refreshToken);
    postData.addQueryItem("client_id", m_oauthClientId);
    if (!m_oauthClientSecret.isEmpty()) {
        postData.addQueryItem("client_secret", m_oauthClientSecret);
    }
    postData.addQueryItem("grant_type", "refresh_token");

    QNetworkRequest request{ QUrl(googleTokenEndpoint) };
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded");

    QNetworkReply *reply = m_networkManager->post(request, postData.toString(QUrl::FullyEncoded).toUtf8());
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();

        if (reply->error() == QNetworkReply::NoError) {
            QJsonObject json = QJsonDocument::fromJson(reply->readAll()).object();
            QString newAccessToken = json.value("access_token").toString();
            QString newRefreshToken = json.value("refresh_token").toString();
            if (!newAccessToken.isEmpty()) {
                setToken(newAccessToken);
                if (!newRefreshToken.isEmpty()) {
                    setRefreshToken(newRefreshToken);
                }
                setSyncing(false);
                syncGoogleDrive();
                return;
            }
        }

        QJsonObject errObj = QJsonDocument::fromJson(reply->readAll()).object();
        QString errMsg = errObj.value("error_description").toString();
        if (errMsg.isEmpty()) {
            errMsg = reply->errorString();
        }
        setSyncing(false);
        setStatusMessage(errMsg);
        emit syncFinished(false, errMsg);
    });
}

void AccountController::logout()
{
    cancelGoogleOAuth();
    m_refreshAttempted = false;
    setLoggedIn(false);
    setEmail("");
    setToken("");
    setRefreshToken("");
    setLastSyncTime("");
    setStatusMessage(tr("Logged out"));
}

void AccountController::sync(bool pushLocalState)
{
    if (!m_isLoggedIn || m_isRestoring || m_isSyncing) {
        return;
    }

    if (isVdsSync()) {
        syncVds(pushLocalState);
        return;
    }

    if (isGoogleDrive()) {
        syncGoogleDrive();
        return;
    }

    setSyncing(true);
    setStatusMessage(tr("Synchronizing settings..."));

    QByteArray currentConfig = m_settingsController->backupAppConfig();

    QUrl url(m_serverUrl + "/api/v1/sync/settings");
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
    request.setRawHeader("Authorization", QString("Bearer %1").arg(m_token).toUtf8());

    QJsonObject syncPayload;
    syncPayload["email"] = m_email;
    syncPayload["timestamp"] = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
    syncPayload["config"] = QString::fromUtf8(currentConfig);

    QNetworkReply *reply = m_networkManager->post(request, QJsonDocument(syncPayload).toJson());
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();

        if (reply->error() == QNetworkReply::NoError) {
            QByteArray responseData = reply->readAll();
            processSyncResponse(responseData);
        } else {
            QByteArray response = reply->readAll();
            QJsonObject errObj = QJsonDocument::fromJson(response).object();
            QString errMsg = errObj.value("error").toString();
            if (errMsg.isEmpty()) {
                errMsg = reply->errorString();
            }
            setSyncing(false);
            setStatusMessage(errMsg);
            emit syncFinished(false, errMsg);
        }
    });
}

void AccountController::syncVds(bool pushLocalState)
{
    ServerCredentials creds = parseStoredVdsUrl(m_serverUrl, m_email, m_token);
    QList<ServerCredentials> allVds = collectAllVdsCredentials(creds);
    if (allVds.isEmpty()) {
        QString errMsg = tr("Invalid VDS sync credentials");
        setStatusMessage(errMsg);
        emit syncFinished(false, errMsg);
        return;
    }

    setSyncing(true);
    const QString initialHost = creds.isValid() ? creds.hostName : allVds.first().hostName;
    setStatusMessage(tr("Synchronizing with VDS %1...").arg(initialHost));

    QByteArray localBackup = m_settingsController->backupAppConfig();
    QPointer<AccountController> self(this);

    auto future = QtConcurrent::run([self, creds, allVds, localBackup, pushLocalState]() {
        const QList<bool> reachability = QtConcurrent::blockingMapped(allVds, [](const ServerCredentials &c) {
            return isTcpHostReachable(c, 2000);
        });

        QList<ServerCredentials> candidates;
        for (int i = 0; i < allVds.size(); ++i) {
            if (reachability.at(i)) {
                candidates.append(allVds.at(i));
            }
        }
        if (candidates.isEmpty()) {
            candidates = allVds;
        }

        ServerCredentials activeCreds;
        QByteArray remoteRaw;
        QByteArray finalConfig;
        bool applyLocally = false;
        ErrorCode lastErr = ErrorCode::InternalError;
        bool syncedPrimary = false;
        QList<ServerCredentials> remainingServers;

        for (int idx = 0; idx < candidates.size(); ++idx) {
            const ServerCredentials &candidate = candidates.at(idx);
            SshSession ssh;
            ErrorCode err = ErrorCode::NoError;
            QByteArray candidateRemote;

            if (!pushLocalState) {
                QString stdOut;
                err = ssh.runScript(
                        candidate,
                        QStringLiteral("sh -c 'if [ -f \"$HOME/.amnezia/sync.json\" ]; then base64 \"$HOME/.amnezia/sync.json\"; fi'"),
                        [&stdOut](const QString &data, libssh::Client &) {
                            stdOut += data;
                            return ErrorCode::NoError;
                        });
                if (err != ErrorCode::NoError) {
                    lastErr = err;
                    continue;
                }
                QString cleanB64 = stdOut.simplified();
                cleanB64.remove(QLatin1Char(' '));
                if (!cleanB64.isEmpty()) {
                    candidateRemote = QByteArray::fromBase64(cleanB64.toUtf8());
                }
            }

            const QByteArray candidateFinal = (pushLocalState || candidateRemote.isEmpty())
                ? localBackup
                : mergeAppConfigs(localBackup, candidateRemote);

            err = ssh.uploadFileToHost(candidate, candidateFinal, QStringLiteral("/tmp/amnezia_sync_upload.json"));
            if (err == ErrorCode::NoError) {
                err = ssh.runScript(
                        candidate,
                        QStringLiteral("sh -c 'mkdir -p \"$HOME/.amnezia\" && chmod 700 \"$HOME/.amnezia\" && chmod 600 /tmp/amnezia_sync_upload.json && mv -f /tmp/amnezia_sync_upload.json \"$HOME/.amnezia/sync.json\"'"));
            }

            if (err == ErrorCode::NoError) {
                activeCreds = candidate;
                remoteRaw = candidateRemote;
                finalConfig = candidateFinal;
                applyLocally = !pushLocalState && !candidateRemote.isEmpty();
                syncedPrimary = true;
                for (int j = idx + 1; j < candidates.size(); ++j) {
                    remainingServers.append(candidates.at(j));
                }
                break;
            }
            lastErr = err;
        }

        if (syncedPrimary && !remainingServers.isEmpty()) {
            QtConcurrent::blockingMap(remainingServers, [&finalConfig](ServerCredentials &mirrorCreds) {
                SshSession mirrorSsh;
                if (mirrorSsh.uploadFileToHost(mirrorCreds, finalConfig, QStringLiteral("/tmp/amnezia_sync_upload.json")) == ErrorCode::NoError) {
                    mirrorSsh.runScript(
                            mirrorCreds,
                            QStringLiteral("sh -c 'mkdir -p \"$HOME/.amnezia\" && chmod 700 \"$HOME/.amnezia\" && chmod 600 /tmp/amnezia_sync_upload.json && mv -f /tmp/amnezia_sync_upload.json \"$HOME/.amnezia/sync.json\"'"));
                }
            });
        }

        if (!self) {
            return;
        }
        const ErrorCode finalErr = syncedPrimary ? ErrorCode::NoError : lastErr;
        QMetaObject::invokeMethod(self.data(), [self, creds, activeCreds, finalErr, finalConfig, applyLocally]() {
            if (!self) {
                return;
            }
            if (finalErr != ErrorCode::NoError || !activeCreds.isValid()) {
                QString errMsg = errorString(finalErr);
                if (errMsg.isEmpty()) {
                    errMsg = tr("Failed to connect to any available VDS for sync");
                }
                self->setSyncing(false);
                self->setStatusMessage(errMsg);
                emit self->syncFinished(false, errMsg);
                return;
            }

            const int oldPort = creds.port > 0 ? creds.port : 22;
            const int newPort = activeCreds.port > 0 ? activeCreds.port : 22;
            if (activeCreds.hostName != creds.hostName || newPort != oldPort) {
                const QString vdsUrl = QStringLiteral("%1%2:%3").arg(vdsUrlPrefix, activeCreds.hostName, QString::number(newPort));
                const QString accountLabel = QStringLiteral("%1@%2:%3").arg(activeCreds.userName, activeCreds.hostName, QString::number(newPort));
                self->setServerUrl(vdsUrl);
                self->setToken(activeCreds.secretData);
                self->setEmail(accountLabel);
                self->setLoggedIn(true);
            }

            if (applyLocally && !self->applyRemoteConfig(finalConfig)) {
                return;
            }

            QString currentTime = QDateTime::currentDateTime().toString("dd.MM.yyyy HH:mm:ss");
            self->setLastSyncTime(currentTime);
            self->setSyncing(false);
            self->setStatusMessage(tr("Synchronized with VDS (%1)").arg(activeCreds.hostName));
            emit self->syncFinished(true, self->statusMessage());
        }, Qt::QueuedConnection);
    });
    Q_UNUSED(future);
}

void AccountController::syncGoogleDrive()
{
    setSyncing(true);
    setStatusMessage(tr("Checking Google Drive AppData..."));

    QNetworkRequest request{ QUrl(gdriveFilesListUrl) };
    request.setRawHeader("Authorization", QString("Bearer %1").arg(m_token).toUtf8());

    QNetworkReply *reply = m_networkManager->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();

        if (reply->error() != QNetworkReply::NoError) {
            int statusCode = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (statusCode == 401 && !m_refreshToken.isEmpty() && !m_oauthClientId.isEmpty() && !m_refreshAttempted) {
                m_refreshAttempted = true;
                refreshGoogleAccessToken();
                return;
            }
            m_refreshAttempted = false;
            QJsonObject errObj = QJsonDocument::fromJson(reply->readAll()).object();
            QString errMsg = errObj.value("error").toObject().value("message").toString();
            if (errMsg.isEmpty()) {
                errMsg = reply->errorString();
            }
            setSyncing(false);
            setStatusMessage(errMsg);
            emit syncFinished(false, errMsg);
            return;
        }

        m_refreshAttempted = false;
        QJsonObject obj = QJsonDocument::fromJson(reply->readAll()).object();
        QJsonArray files = obj.value("files").toArray();
        if (files.isEmpty()) {
            uploadGoogleDriveFile(QString(), m_settingsController->backupAppConfig());
        } else {
            QString fileId = files.first().toObject().value("id").toString();
            downloadGoogleDriveFile(fileId);
        }
    });
}

void AccountController::downloadGoogleDriveFile(const QString &fileId)
{
    setStatusMessage(tr("Downloading backup from Google Drive..."));

    QNetworkRequest request{ QUrl(QString("https://www.googleapis.com/drive/v3/files/%1?alt=media").arg(fileId)) };
    request.setRawHeader("Authorization", QString("Bearer %1").arg(m_token).toUtf8());

    QNetworkReply *reply = m_networkManager->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, fileId]() {
        reply->deleteLater();

        if (reply->error() != QNetworkReply::NoError) {
            QString errMsg = reply->errorString();
            setSyncing(false);
            setStatusMessage(errMsg);
            emit syncFinished(false, errMsg);
            return;
        }

        QByteArray remoteConfig = reply->readAll();
        if (!remoteConfig.isEmpty()) {
            if (!applyRemoteConfig(remoteConfig)) {
                return;
            }
        }
        uploadGoogleDriveFile(fileId, m_settingsController->backupAppConfig());
    });
}

void AccountController::uploadGoogleDriveFile(const QString &fileId, const QByteArray &configData)
{
    setStatusMessage(tr("Uploading backup to Google Drive..."));

    QNetworkReply *reply = nullptr;
    if (fileId.isEmpty()) {
        QByteArray boundary = "amnezia_drive_sync_boundary";
        QJsonObject metadata;
        metadata["name"] = gdriveSyncFileName;
        metadata["parents"] = QJsonArray { QStringLiteral("appDataFolder") };

        QByteArray body;
        body.append("--" + boundary + "\r\n");
        body.append("Content-Type: application/json; charset=UTF-8\r\n\r\n");
        body.append(QJsonDocument(metadata).toJson(QJsonDocument::Compact));
        body.append("\r\n--" + boundary + "\r\n");
        body.append("Content-Type: application/json\r\n\r\n");
        body.append(configData);
        body.append("\r\n--" + boundary + "--\r\n");

        QNetworkRequest request{ QUrl(QStringLiteral("https://www.googleapis.com/upload/drive/v3/files?uploadType=multipart")) };
        request.setRawHeader("Authorization", QString("Bearer %1").arg(m_token).toUtf8());
        request.setHeader(QNetworkRequest::ContentTypeHeader, QString("multipart/related; boundary=%1").arg(QString::fromLatin1(boundary)));
        reply = m_networkManager->post(request, body);
    } else {
        QNetworkRequest request{ QUrl(QString("https://www.googleapis.com/upload/drive/v3/files/%1?uploadType=media").arg(fileId)) };
        request.setRawHeader("Authorization", QString("Bearer %1").arg(m_token).toUtf8());
        request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
        reply = m_networkManager->sendCustomRequest(request, "PATCH", configData);
    }

    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();

        if (reply->error() == QNetworkReply::NoError) {
            QString currentTime = QDateTime::currentDateTime().toString("dd.MM.yyyy HH:mm:ss");
            setLastSyncTime(currentTime);
            setSyncing(false);
            setStatusMessage(tr("Settings synchronized with Google Drive"));
            emit syncFinished(true, m_statusMessage);
        } else {
            QJsonObject errObj = QJsonDocument::fromJson(reply->readAll()).object();
            QString errMsg = errObj.value("error").toObject().value("message").toString();
            if (errMsg.isEmpty()) {
                errMsg = reply->errorString();
            }
            setSyncing(false);
            setStatusMessage(errMsg);
            emit syncFinished(false, errMsg);
        }
    });
}

bool AccountController::applyRemoteConfig(const QByteArray &remoteConfig)
{
    m_isRestoring = true;
    ErrorCode err = m_settingsController->restoreAppConfigFromData(remoteConfig);
    m_isRestoring = false;

    if (err != ErrorCode::NoError) {
        setSyncing(false);
        QString errMsg = tr("Failed to restore synchronized settings");
        setStatusMessage(errMsg);
        emit syncFinished(false, errMsg);
        return false;
    }

    emit settingsRestoredFromSync();
    return true;
}

void AccountController::processSyncResponse(const QByteArray &data)
{
    QJsonParseError parseError;
    QJsonDocument doc = QJsonDocument::fromJson(data, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        setSyncing(false);
        QString errMsg = tr("Invalid sync response from server");
        setStatusMessage(errMsg);
        emit syncFinished(false, errMsg);
        return;
    }

    QJsonObject json = doc.object();
    if (json.contains("config")) {
        QByteArray remoteConfig = json.value("config").toString().toUtf8();
        if (!remoteConfig.isEmpty()) {
            if (!applyRemoteConfig(remoteConfig)) {
                return;
            }
        }
    }

    QString currentTime = QDateTime::currentDateTime().toString("dd.MM.yyyy HH:mm:ss");
    setLastSyncTime(currentTime);
    setSyncing(false);
    setStatusMessage(tr("Settings synchronized with account"));
    emit syncFinished(true, m_statusMessage);
}
