#include "updateController.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>

#include "amneziaApplication.h"
#include "logger.h"
#include "core/utils/appUiConfig.h"
#include "version.h"

#if defined(Q_OS_ANDROID)
    #include "platforms/android/android_controller.h"
#endif

namespace
{
    Logger logger("UpdateController");

    const QLatin1String kGithubLatestReleaseUrl("https://api.github.com/repos/amdallz/amnezia-sync/releases/latest");
    const QLatin1String kUserAgent("AmneziaSync");

#if defined(Q_OS_WINDOWS)
    const QString kInstallerLocalPath = QStandardPaths::writableLocation(QStandardPaths::TempLocation) + "/AmneziaSync_installer.exe";
    const QString kZipLocalPath = QStandardPaths::writableLocation(QStandardPaths::TempLocation) + "/AmneziaSync_update.zip";
#elif defined(Q_OS_MACOS) && !defined(MACOS_NE)
    const QLatin1String kInstallerRemoteFileNamePattern("AmneziaVPN_%1_macos_x64.pkg");
    const QString kInstallerLocalPath = QStandardPaths::writableLocation(QStandardPaths::TempLocation) + "/AmneziaVPN.pkg";
#elif defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    const QLatin1String kInstallerRemoteFileNamePattern("AmneziaVPN_%1_linux_x64.run");
    const QString kInstallerLocalPath = QStandardPaths::writableLocation(QStandardPaths::TempLocation) + "/AmneziaVPN.run";
#endif

    QString normalizeVersionString(const QString &rawTag)
    {
        QString v = rawTag.trimmed();
        if (v.startsWith(QLatin1Char('v'), Qt::CaseInsensitive)) {
            v = v.mid(1);
        }
        static const QRegularExpression re(QStringLiteral("^(\\d+(?:\\.\\d+)*)"));
        const QRegularExpressionMatch match = re.match(v);
        return match.hasMatch() ? match.captured(1) : v;
    }

    QList<int> parseVersionParts(const QString &versionText)
    {
        QList<int> parts;
        const QString normalized = normalizeVersionString(versionText);
        for (const QString &segment : normalized.split(QLatin1Char('.'), Qt::SkipEmptyParts)) {
            bool ok = false;
            const int num = segment.toInt(&ok);
            if (!ok) {
                break;
            }
            parts.append(num);
        }
        return parts;
    }

    bool isRemoteVersionNewer(const QString &remoteTag, const QString &localVersion)
    {
        const QList<int> remoteParts = parseVersionParts(remoteTag);
        const QList<int> localParts = parseVersionParts(localVersion);
        if (remoteParts.isEmpty() || localParts.isEmpty()) {
            return false;
        }
        const qsizetype maxLen = qMax(remoteParts.size(), localParts.size());
        for (qsizetype i = 0; i < maxLen; ++i) {
            const int r = i < remoteParts.size() ? remoteParts.at(i) : 0;
            const int l = i < localParts.size() ? localParts.at(i) : 0;
            if (r > l) {
                return true;
            }
            if (r < l) {
                return false;
            }
        }
        return false;
    }

    void parseReleaseBody(const QString &body, QString &description, QStringList &newFeatures)
    {
        description.clear();
        newFeatures.clear();

        const QStringList lines = body.split(QLatin1Char('\n'));
        for (const QString &rawLine : lines) {
            QString line = rawLine.trimmed();
            if (line.isEmpty() || line.startsWith(QLatin1String("###")) || line.startsWith(QLatin1String("##"))) {
                continue;
            }
            if (line.startsWith(QLatin1String("- ")) || line.startsWith(QLatin1String("* "))) {
                QString item = line.mid(2).trimmed();
                item.remove(QStringLiteral("**"));
                if (!item.isEmpty()) {
                    newFeatures.append(item);
                }
            } else if (description.isEmpty()) {
                line.remove(QStringLiteral("**"));
                description = line;
            }
        }
    }
}

UpdateController::UpdateController(SecureAppSettingsRepository* appSettingsRepository, QObject *parent)
    : QObject(parent), m_appSettingsRepository(appSettingsRepository)
{
}

QString UpdateController::getVersion() const
{
    return m_version;
}

QString UpdateController::getReleaseDate() const
{
    return m_releaseDate;
}

QString UpdateController::getDescription() const
{
    return m_description;
}

QStringList UpdateController::getTags() const
{
    return m_tags;
}

QStringList UpdateController::getNewFeatures() const
{
    return m_newFeatures;
}

QStringList UpdateController::getImprovements() const
{
    return m_improvements;
}

QStringList UpdateController::getBugFixes() const
{
    return m_bugFixes;
}

UpdateState::State UpdateController::getUpdateState() const
{
    return m_updateState;
}

bool UpdateController::isStoreUpdate() const
{
#if defined(Q_OS_IOS) || defined(MACOS_NE)
    return true;
#elif defined(Q_OS_ANDROID)
    return AndroidController::instance()->isPlay();
#else
    return false;
#endif
}

void UpdateController::setUpdateState(UpdateState::State state)
{
    if (m_updateState == state) {
        return;
    }
    m_updateState = state;
    emit updateStateChanged();
}

bool UpdateController::isUpdateCheckRunning() const
{
    return m_updateCheckRunning;
}

void UpdateController::setUpdateCheckRunning(bool running)
{
    if (m_updateCheckRunning == running) {
        return;
    }
    m_updateCheckRunning = running;
    emit updateCheckRunningChanged();
}

void UpdateController::checkForUpdates()
{
#if !CLIENT_ENABLE_APP_UPDATES
    return;
#endif

    if (m_updateCheckRunning) {
        return;
    }
    setUpdateCheckRunning(true);

    QTimer::singleShot(800, this, [this]() {
        QNetworkRequest request{ QUrl(kGithubLatestReleaseUrl) };
        request.setTransferTimeout(15000);
        request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
        request.setRawHeader("Accept", "application/vnd.github+json");
        request.setRawHeader("User-Agent", kUserAgent.latin1());

        QNetworkReply *reply = amnApp->networkManager()->get(request);
        QObject::connect(reply, &QNetworkReply::finished, this, [this, reply]() {
            reply->deleteLater();
            setUpdateCheckRunning(false);

            if (reply->error() != QNetworkReply::NoError) {
                logger.error() << "GitHub release check failed:" << reply->errorString();
                emit updateCheckFailed();
                return;
            }

            const QJsonObject releaseObj = QJsonDocument::fromJson(reply->readAll()).object();
            if (releaseObj.isEmpty() || releaseObj.value(QStringLiteral("draft")).toBool()
                || releaseObj.value(QStringLiteral("prerelease")).toBool()) {
                emit updateNotFound();
                return;
            }

            const QString tagName = releaseObj.value(QStringLiteral("tag_name")).toString();
            if (!isRemoteVersionNewer(tagName, QStringLiteral(APP_VERSION))) {
                logger.info() << "No application update available, current:" << QStringLiteral(APP_VERSION)
                              << "latest:" << tagName;
                emit updateNotFound();
                return;
            }

            m_version = normalizeVersionString(tagName);
            m_releaseDate = releaseObj.value(QStringLiteral("published_at")).toString();
            m_releasePageUrl = releaseObj.value(QStringLiteral("html_url")).toString();
            m_tags = QStringList{ QStringLiteral("GitHub") };
            m_improvements.clear();
            m_bugFixes.clear();
            parseReleaseBody(releaseObj.value(QStringLiteral("body")).toString(), m_description, m_newFeatures);
            if (m_description.isEmpty()) {
                m_description = releaseObj.value(QStringLiteral("name")).toString();
            }

            m_downloadAssetUrl.clear();
            const QJsonArray assets = releaseObj.value(QStringLiteral("assets")).toArray();
#if defined(Q_OS_ANDROID)
            for (const QJsonValue &val : assets) {
                const QJsonObject asset = val.toObject();
                const QString name = asset.value(QStringLiteral("name")).toString();
                if (name.endsWith(QStringLiteral(".apk"), Qt::CaseInsensitive)) {
                    m_downloadAssetUrl = asset.value(QStringLiteral("browser_download_url")).toString();
                    break;
                }
            }
#elif defined(Q_OS_WINDOWS)
            QString zipUrl;
            for (const QJsonValue &val : assets) {
                const QJsonObject asset = val.toObject();
                const QString name = asset.value(QStringLiteral("name")).toString();
                const QString url = asset.value(QStringLiteral("browser_download_url")).toString();
                if (name.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive)) {
                    m_downloadAssetUrl = url;
                    break;
                }
                if (name.endsWith(QStringLiteral(".zip"), Qt::CaseInsensitive) && zipUrl.isEmpty()) {
                    zipUrl = url;
                }
            }
            if (m_downloadAssetUrl.isEmpty()) {
                m_downloadAssetUrl = zipUrl;
            }
#endif

            logger.info() << "GitHub update available:" << m_version;
            setUpdateState(UpdateState::State::Idle);
            emit updateFound();
        });
    });
}

void UpdateController::openStorePage() const
{
#if defined(Q_OS_IOS)
    QDesktopServices::openUrl(QUrl(QLatin1String(APP_IOS_STORE_URL_FALLBACK)));
#elif defined(MACOS_NE)
    QDesktopServices::openUrl(QUrl(QStringLiteral("https://apps.apple.com/app/id1600529900")));
#elif defined(Q_OS_ANDROID)
    QDesktopServices::openUrl(
            QUrl(QStringLiteral("https://play.google.com/store/apps/details?id=%1").arg(QLatin1String(APP_ANDROID_PACKAGE))));
#endif
}

void UpdateController::startUpdate()
{
    if (isStoreUpdate()) {
        openStorePage();
        return;
    }

#if defined(Q_OS_ANDROID)
    const QString targetUrl = !m_downloadAssetUrl.isEmpty() ? m_downloadAssetUrl : m_releasePageUrl;
    if (targetUrl.isEmpty()) {
        logger.error() << "Release download URL is empty";
        setUpdateState(UpdateState::State::DownloadError);
        return;
    }
    QDesktopServices::openUrl(QUrl(targetUrl));
#elif !defined(Q_OS_IOS) && !defined(MACOS_NE)
    if (m_downloadAssetUrl.isEmpty()) {
        if (!m_releasePageUrl.isEmpty()) {
            QDesktopServices::openUrl(QUrl(m_releasePageUrl));
            return;
        }
        setUpdateState(UpdateState::State::DownloadError);
        return;
    }
    downloadInstaller();
#endif
}

QString UpdateController::composeDownloadUrl() const
{
    if (!m_downloadAssetUrl.isEmpty()) {
        return m_downloadAssetUrl;
    }
#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS) && !defined(MACOS_NE) && !defined(Q_OS_WINDOWS)
    if (m_downloadBaseUrl.isEmpty() || m_version.isEmpty()) {
        return QString();
    }
    const QString fileName = QString(kInstallerRemoteFileNamePattern).arg(m_version);
    return m_downloadBaseUrl + "/" + fileName;
#else
    return QString();
#endif
}

void UpdateController::downloadInstaller()
{
#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS) && !defined(MACOS_NE)
    if (m_updateState == UpdateState::State::Downloading) {
        return;
    }

    const QString downloadUrl = composeDownloadUrl();
    if (downloadUrl.isEmpty()) {
        logger.error() << "Download URL is empty";
        setUpdateState(UpdateState::State::DownloadError);
        return;
    }

    setUpdateState(UpdateState::State::Downloading);

    QNetworkRequest request;
    request.setTransferTimeout(120000);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setRawHeader("User-Agent", kUserAgent.latin1());
    request.setUrl(QUrl(downloadUrl));

    QNetworkReply *reply = amnApp->networkManager()->get(request);

    QObject::connect(reply, &QNetworkReply::finished, this, [this, reply, downloadUrl]() {
        reply->deleteLater();

        if (reply->error() != QNetworkReply::NoError) {
            logger.error() << "Installer download failed, network error:" << static_cast<int>(reply->error())
                           << reply->errorString();
            setUpdateState(UpdateState::State::DownloadError);
            return;
        }

#if defined(Q_OS_WINDOWS)
        m_downloadedFilePath = downloadUrl.endsWith(QStringLiteral(".zip"), Qt::CaseInsensitive)
                ? kZipLocalPath
                : kInstallerLocalPath;
#else
        m_downloadedFilePath = kInstallerLocalPath;
#endif

        QFile file(m_downloadedFilePath);
        if (!file.open(QIODevice::WriteOnly)) {
            logger.error() << "Failed to open installer file for writing:" << m_downloadedFilePath
                           << "Error:" << file.errorString();
            setUpdateState(UpdateState::State::DownloadError);
            return;
        }

        if (file.write(reply->readAll()) == -1) {
            logger.error() << "Failed to write installer data to file:" << m_downloadedFilePath
                           << "Error:" << file.errorString();
            file.close();
            setUpdateState(UpdateState::State::DownloadError);
            return;
        }

        file.close();
        setUpdateState(UpdateState::State::ReadyToInstall);
    });
#endif
}

void UpdateController::installUpdate()
{
#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS) && !defined(MACOS_NE)
    if (m_updateState != UpdateState::State::ReadyToInstall || m_downloadedFilePath.isEmpty()) {
        logger.error() << "Installer is not downloaded yet";
        return;
    }

    #if defined(Q_OS_WINDOWS)
    runWindowsInstaller(m_downloadedFilePath);
    #elif defined(Q_OS_MACOS) && !defined(MACOS_NE)
    runMacInstaller(m_downloadedFilePath);
    #elif defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    runLinuxInstaller(m_downloadedFilePath);
    #endif
#endif
}

#if defined(Q_OS_WINDOWS)
int UpdateController::runWindowsInstaller(const QString &installerPath)
{
    if (installerPath.endsWith(QStringLiteral(".zip"), Qt::CaseInsensitive)) {
        const QString appDir = QDir::toNativeSeparators(QCoreApplication::applicationDirPath());
        const QString stageDir = QDir::toNativeSeparators(
                QStandardPaths::writableLocation(QStandardPaths::TempLocation) + "/AmneziaSync_stage");
        const QString zipNative = QDir::toNativeSeparators(installerPath);
        const QString exeNative = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());

        auto psQuote = [](QString s) {
            return QStringLiteral("'") + s.replace(QLatin1Char('\''), QStringLiteral("''")) + QStringLiteral("'");
        };

        const QString psScript = QStringLiteral(
                "Start-Sleep -Seconds 2; "
                "$zip = %1; $stage = %2; $appDir = %3; $exe = %4; "
                "if (Test-Path $stage) { Remove-Item -Recurse -Force $stage -ErrorAction SilentlyContinue }; "
                "Expand-Archive -Path $zip -DestinationPath $stage -Force; "
                "$svc = Get-Service -Name 'AmneziaVPN-service' -ErrorAction SilentlyContinue; "
                "$wasRunning = ($svc -and $svc.Status -eq 'Running'); "
                "if ($wasRunning) { Stop-Service -Name 'AmneziaVPN-service' -Force -ErrorAction SilentlyContinue; Start-Sleep -Seconds 1 }; "
                "try { Copy-Item -Path (Join-Path $stage '*') -Destination $appDir -Recurse -Force -ErrorAction Stop; "
                "if ($wasRunning) { Start-Service -Name 'AmneziaVPN-service' -ErrorAction SilentlyContinue }; "
                "Start-Process -FilePath $exe } "
                "catch { Start-Process -FilePath 'explorer.exe' -ArgumentList $stage }")
                                         .arg(psQuote(zipNative), psQuote(stageDir), psQuote(appDir), psQuote(exeNative));

        const bool started = QProcess::startDetached(
                QStringLiteral("powershell.exe"),
                QStringList{ QStringLiteral("-NoProfile"), QStringLiteral("-WindowStyle"),
                             QStringLiteral("Hidden"), QStringLiteral("-ExecutionPolicy"),
                             QStringLiteral("Bypass"), QStringLiteral("-Command"), psScript });
        if (started) {
            QTimer::singleShot(200, qApp, &QCoreApplication::quit);
            return 0;
        }
        return -1;
    }

    qint64 pid;
    bool success = QProcess::startDetached(installerPath, QStringList(), QString(), &pid);

    if (success) {
        logger.info() << "Installation process started with PID:" << pid;
    } else {
        logger.error() << "Failed to start installation process";
        return -1;
    }

    return 0;
}
#endif

#if defined(Q_OS_MACOS) && !defined(MACOS_NE)
int UpdateController::runMacInstaller(const QString &installerPath)
{
    // Create temporary directory for extraction
    QTemporaryDir extractDir;
    extractDir.setAutoRemove(false);
    if (!extractDir.isValid()) {
        logger.error() << "Failed to create temporary directory";
        return -1;
    }
    logger.info() << "Temporary directory created:" << extractDir.path();

    // Create script file in the temporary directory
    QString scriptPath = extractDir.path() + "/mac_installer.sh";
    QFile scriptFile(scriptPath);
    if (!scriptFile.open(QIODevice::WriteOnly)) {
        logger.error() << "Failed to create script file";
        return -1;
    }

    // Get script content from registry
    QString scriptContent = amnezia::scriptData(amnezia::ClientScriptType::mac_installer);
    if (scriptContent.isEmpty()) {
        logger.error() << "macOS installer script content is empty";
        scriptFile.close();
        return -1;
    }

    scriptFile.write(scriptContent.toUtf8());
    scriptFile.close();
    logger.info() << "Script file created:" << scriptPath;

    // Make script executable
    QFile::setPermissions(scriptPath, QFile::permissions(scriptPath) | QFile::ExeUser);

    // Start detached process
    qint64 pid;
    bool success =
            QProcess::startDetached("/bin/bash", QStringList() << scriptPath << extractDir.path() << installerPath, extractDir.path(), &pid);

    if (success) {
        logger.info() << "Installation process started with PID:" << pid;
    } else {
        logger.error() << "Failed to start installation process";
        return -1;
    }

    return 0;
}
#endif

#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
int UpdateController::runLinuxInstaller(const QString &installerPath)
{
    QFile::setPermissions(installerPath, QFile::permissions(installerPath) | QFile::ExeUser);

    qint64 pid;
    bool success = QProcess::startDetached(installerPath, QStringList(), QString(), &pid);

    if (success) {
        logger.info() << "Installation process started with PID:" << pid;
    } else {
        logger.error() << "Failed to start installation process";
        return -1;
    }

    return 0;
}
#endif
