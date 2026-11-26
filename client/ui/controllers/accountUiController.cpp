#include "accountUiController.h"

#include "core/controllers/accountController.h"

AccountUiController::AccountUiController(AccountController *accountController, QObject *parent)
    : QObject(parent), m_accountController(accountController)
{
    connect(m_accountController, &AccountController::loginStateChanged, this, &AccountUiController::loginStateChanged);
    connect(m_accountController, &AccountController::serverUrlChanged, this, &AccountUiController::serverUrlChanged);
    connect(m_accountController, &AccountController::syncStateChanged, this, &AccountUiController::syncStateChanged);
    connect(m_accountController, &AccountController::statusMessageChanged, this, &AccountUiController::statusMessageChanged);
    connect(m_accountController, &AccountController::oauthConfigChanged, this, &AccountUiController::oauthConfigChanged);
    connect(m_accountController, &AccountController::browserAuthStateChanged, this, &AccountUiController::browserAuthStateChanged);
    connect(m_accountController, &AccountController::autoEnableVdsSyncChanged, this, &AccountUiController::autoEnableVdsSyncChanged);
    connect(m_accountController, &AccountController::configuredVdsChanged, this, &AccountUiController::configuredVdsChanged);
    connect(m_accountController, &AccountController::loginSucceeded, this, &AccountUiController::loginSucceeded);
    connect(m_accountController, &AccountController::loginFailed, this, &AccountUiController::loginFailed);
    connect(m_accountController, &AccountController::syncFinished, this, &AccountUiController::syncFinished);
}

bool AccountUiController::isLoggedIn() const
{
    return m_accountController->isLoggedIn();
}

QString AccountUiController::email() const
{
    return m_accountController->email();
}

QString AccountUiController::serverUrl() const
{
    return m_accountController->serverUrl();
}

bool AccountUiController::isSyncing() const
{
    return m_accountController->isSyncing();
}

QString AccountUiController::lastSyncTime() const
{
    return m_accountController->lastSyncTime();
}

QString AccountUiController::statusMessage() const
{
    return m_accountController->statusMessage();
}

bool AccountUiController::isGoogleDrive() const
{
    return m_accountController->isGoogleDrive();
}

bool AccountUiController::isVdsSync() const
{
    return m_accountController->isVdsSync();
}

bool AccountUiController::autoEnableVdsSync() const
{
    return m_accountController->autoEnableVdsSync();
}

void AccountUiController::setAutoEnableVdsSync(bool enabled)
{
    m_accountController->setAutoEnableVdsSync(enabled);
}

bool AccountUiController::hasConfiguredVds() const
{
    return m_accountController->hasConfiguredVds();
}

QString AccountUiController::configuredVdsLabel() const
{
    return m_accountController->configuredVdsLabel();
}

QString AccountUiController::oauthClientId() const
{
    return m_accountController->oauthClientId();
}

QString AccountUiController::oauthClientSecret() const
{
    return m_accountController->oauthClientSecret();
}

bool AccountUiController::hasRefreshToken() const
{
    return m_accountController->hasRefreshToken();
}

bool AccountUiController::isWaitingBrowserAuth() const
{
    return m_accountController->isWaitingBrowserAuth();
}

void AccountUiController::login(const QString &email, const QString &password, const QString &serverUrl)
{
    m_accountController->login(email, password, serverUrl);
}

void AccountUiController::loginVds(const QString &hostInput, const QString &username, const QString &secretData, const QString &serverName)
{
    m_accountController->loginVds(hostInput, username, secretData, serverName);
}

void AccountUiController::connectConfiguredVds()
{
    m_accountController->connectConfiguredVds();
}

void AccountUiController::connectVdsById(const QString &serverId)
{
    m_accountController->connectVdsById(serverId);
}

bool AccountUiController::isVdsHostActive(const QString &hostName) const
{
    return m_accountController->isVdsHostActive(hostName);
}

void AccountUiController::loginGoogleDrive(const QString &email, const QString &accessToken)
{
    m_accountController->loginGoogleDrive(email, accessToken);
}

void AccountUiController::startGoogleOAuth(const QString &clientId, const QString &clientSecret)
{
    m_accountController->startGoogleOAuth(clientId, clientSecret);
}

void AccountUiController::cancelGoogleOAuth()
{
    m_accountController->cancelGoogleOAuth();
}

void AccountUiController::logout()
{
    m_accountController->logout();
}

void AccountUiController::syncSettings()
{
    m_accountController->sync();
}
