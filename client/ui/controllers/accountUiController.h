#ifndef ACCOUNTUICONTROLLER_H
#define ACCOUNTUICONTROLLER_H

#include <QObject>
#include <QString>

class AccountController;

class AccountUiController : public QObject
{
    Q_OBJECT

    Q_PROPERTY(bool isLoggedIn READ isLoggedIn NOTIFY loginStateChanged)
    Q_PROPERTY(QString email READ email NOTIFY loginStateChanged)
    Q_PROPERTY(QString serverUrl READ serverUrl NOTIFY serverUrlChanged)
    Q_PROPERTY(bool isSyncing READ isSyncing NOTIFY syncStateChanged)
    Q_PROPERTY(QString lastSyncTime READ lastSyncTime NOTIFY syncStateChanged)
    Q_PROPERTY(QString statusMessage READ statusMessage NOTIFY statusMessageChanged)
    Q_PROPERTY(bool isGoogleDrive READ isGoogleDrive NOTIFY loginStateChanged)
    Q_PROPERTY(bool isVdsSync READ isVdsSync NOTIFY loginStateChanged)
    Q_PROPERTY(bool autoEnableVdsSync READ autoEnableVdsSync WRITE setAutoEnableVdsSync NOTIFY autoEnableVdsSyncChanged)
    Q_PROPERTY(bool hasConfiguredVds READ hasConfiguredVds NOTIFY configuredVdsChanged)
    Q_PROPERTY(QString configuredVdsLabel READ configuredVdsLabel NOTIFY configuredVdsChanged)
    Q_PROPERTY(QString oauthClientId READ oauthClientId NOTIFY oauthConfigChanged)
    Q_PROPERTY(QString oauthClientSecret READ oauthClientSecret NOTIFY oauthConfigChanged)
    Q_PROPERTY(bool hasRefreshToken READ hasRefreshToken NOTIFY oauthConfigChanged)
    Q_PROPERTY(bool isWaitingBrowserAuth READ isWaitingBrowserAuth NOTIFY browserAuthStateChanged)

public:
    explicit AccountUiController(AccountController *accountController, QObject *parent = nullptr);
    ~AccountUiController() override = default;

    bool isLoggedIn() const;
    QString email() const;
    QString serverUrl() const;
    bool isSyncing() const;
    QString lastSyncTime() const;
    QString statusMessage() const;
    bool isGoogleDrive() const;
    bool isVdsSync() const;
    bool autoEnableVdsSync() const;
    void setAutoEnableVdsSync(bool enabled);
    bool hasConfiguredVds() const;
    QString configuredVdsLabel() const;
    QString oauthClientId() const;
    QString oauthClientSecret() const;
    bool hasRefreshToken() const;
    bool isWaitingBrowserAuth() const;

    Q_INVOKABLE void login(const QString &email, const QString &password, const QString &serverUrl = "");
    Q_INVOKABLE void loginVds(const QString &hostInput, const QString &username, const QString &secretData, const QString &serverName = "");
    Q_INVOKABLE void connectConfiguredVds();
    Q_INVOKABLE void connectVdsById(const QString &serverId);
    Q_INVOKABLE bool isVdsHostActive(const QString &hostName) const;
    Q_INVOKABLE void loginGoogleDrive(const QString &email, const QString &accessToken);
    Q_INVOKABLE void startGoogleOAuth(const QString &clientId, const QString &clientSecret = "");
    Q_INVOKABLE void cancelGoogleOAuth();
    Q_INVOKABLE void logout();
    Q_INVOKABLE void syncSettings();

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

private:
    AccountController *m_accountController;
};

#endif
