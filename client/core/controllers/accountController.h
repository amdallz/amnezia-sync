#ifndef ACCOUNTCONTROLLER_H
#define ACCOUNTCONTROLLER_H

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTcpServer>
#include <QUrl>

#include "core/utils/commonStructs.h"

class SecureAppSettingsRepository;
class SecureServersRepository;
class SettingsController;

class AccountController : public QObject
{
    Q_OBJECT

public:
    explicit AccountController(SecureServersRepository *serversRepository,
                             SecureAppSettingsRepository *appSettingsRepository,
                             SettingsController *settingsController,
                             QObject *parent = nullptr);
    ~AccountController() override = default;

    bool isLoggedIn() const;
    QString email() const;
    QString token() const;
    QString serverUrl() const;
    QString lastSyncTime() const;
    bool isSyncing() const;
    QString statusMessage() const;
    bool isGoogleDrive() const;
    bool isVdsSync() const;
    QString oauthClientId() const;
    QString oauthClientSecret() const;
    bool hasRefreshToken() const;
    bool isWaitingBrowserAuth() const;
    bool autoEnableVdsSync() const;
    bool hasConfiguredVds() const;
    QString configuredVdsLabel() const;

    void setAutoEnableVdsSync(bool enabled);

    void login(const QString &email, const QString &password, const QString &serverUrl = QString());
    void loginVds(const QString &hostInput, const QString &username, const QString &secretData, const QString &serverName = QString());
    void configureVdsFromServer(const amnezia::ServerCredentials &credentials);
    void connectConfiguredVds();
    void connectVdsById(const QString &serverId);
    bool isVdsHostActive(const QString &hostName) const;
    void loginGoogleDrive(const QString &email, const QString &accessToken);
    void startGoogleOAuth(const QString &clientId, const QString &clientSecret = QString());
    void cancelGoogleOAuth();
    void logout();
    void sync(bool pushLocalState = false);

signals:
    void loginStateChanged();
    void serverUrlChanged();
    void syncStateChanged();
    void statusMessageChanged();
    void oauthConfigChanged();
    void browserAuthStateChanged();
    void autoEnableVdsSyncChanged();
    void configuredVdsChanged();
    void loginSucceeded();
    void loginFailed(const QString &error);
    void syncFinished(bool success, const QString &message);
    void settingsRestoredFromSync();
    void vdsNeedsContainerScan(const QString &serverId);

private:
    QString ensureVdsServerInRepository(const amnezia::ServerCredentials &credentials, const QString &serverName);
    QList<amnezia::ServerCredentials> collectAllVdsCredentials(const amnezia::ServerCredentials &primary) const;
    void setLoggedIn(bool loggedIn);
    void setEmail(const QString &email);
    void setToken(const QString &token);
    void setRefreshToken(const QString &refreshToken);
    void setOAuthClientId(const QString &clientId);
    void setOAuthClientSecret(const QString &clientSecret);
    void setServerUrl(const QString &url);
    void setLastSyncTime(const QString &time);
    void setSyncing(bool syncing);
    void setWaitingBrowserAuth(bool waiting);
    void setStatusMessage(const QString &msg);

    void processSyncResponse(const QByteArray &data);
    void syncVds(bool pushLocalState);
    void syncGoogleDrive();
    void downloadGoogleDriveFile(const QString &fileId);
    void uploadGoogleDriveFile(const QString &fileId, const QByteArray &configData);
    void exchangeGoogleAuthCode(const QString &code, const QString &redirectUri);
    void refreshGoogleAccessToken();
    bool applyRemoteConfig(const QByteArray &remoteConfig);

    SecureServersRepository *m_serversRepository;
    SecureAppSettingsRepository *m_appSettingsRepository;
    SettingsController *m_settingsController;
    QNetworkAccessManager *m_networkManager;
    QTcpServer *m_oauthServer = nullptr;

    bool m_isLoggedIn = false;
    QString m_email;
    QString m_token;
    QString m_refreshToken;
    QString m_oauthClientId;
    QString m_oauthClientSecret;
    QString m_serverUrl;
    QString m_lastSyncTime;
    bool m_isSyncing = false;
    bool m_isRestoring = false;
    bool m_isWaitingBrowserAuth = false;
    bool m_refreshAttempted = false;
    bool m_autoEnableVdsSync = true;
    QString m_oauthState;
    QString m_oauthCodeVerifier;
    QString m_oauthRedirectUri;
    QString m_statusMessage;
};

#endif
