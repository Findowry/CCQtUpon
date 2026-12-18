#include "api/TokenStore.h"

#include <QDir>
#include <QFile>
#include <QFileDevice>
#include <QFileInfo>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>

namespace ccqt {
namespace {

constexpr QFileDevice::Permissions kOwnerReadWrite =
    QFileDevice::ReadOwner | QFileDevice::WriteOwner;

} // namespace

QString TokenStore::tokenFilePath()
{
    QString configRoot = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    if (configRoot.isEmpty()) {
        configRoot = QDir::home().filePath(QStringLiteral(".config"));
    }
    return QDir(configRoot).filePath(QStringLiteral("ccqtupon/token"));
}

QString TokenStore::loadToken()
{
    QFile file(tokenFilePath());
    if (!file.exists() || !file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    return QString::fromUtf8(file.readAll()).trimmed();
}

bool TokenStore::saveToken(const QString& token)
{
    const QString trimmed = token.trimmed();
    if (trimmed.isEmpty()) {
        removeToken();
        return true;
    }

    const QString path = tokenFilePath();
    const QFileInfo fi(path);
    QDir dir = fi.dir();
    if (!dir.exists() && !dir.mkpath(QStringLiteral("."))) {
        return false;
    }

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    file.setPermissions(kOwnerReadWrite);

    const QByteArray data = trimmed.toUtf8() + '\n';
    if (file.write(data) != data.size()) {
        file.cancelWriting();
        return false;
    }
    if (!file.commit()) {
        return false;
    }

    QFile::setPermissions(path, kOwnerReadWrite);
    return true;
}

void TokenStore::removeToken()
{
    const QString path = tokenFilePath();
    if (QFile::exists(path)) {
        QFile::remove(path);
    }
}

void TokenStore::migrateLegacySettingsAndToken()
{
    QSettings confSettings(QSettings::NativeFormat,
                           QSettings::UserScope,
                           QStringLiteral("ccqtupon"),
                           QStringLiteral("ccqtupon"));
    const QSettings iniSettings(QSettings::IniFormat,
                                QSettings::UserScope,
                                QStringLiteral("ccqtupon"),
                                QStringLiteral("ccqtupon"));

    const QString confPath = confSettings.fileName();
    const QString iniPath = iniSettings.fileName();

    // Step 1: Migrate legacy ccqtupon.ini (non-token keys -> ccqtupon.conf, token -> token file),
    // then remove the obsolete .ini file once migration succeeds.
    if (!confPath.isEmpty() && !iniPath.isEmpty() && confPath != iniPath && QFile::exists(iniPath)) {
        bool iniMigratedOk = true;
        const QString iniToken =
            iniSettings.value(QStringLiteral("connection/token")).toString().trimmed();

        if (!QFile::exists(confPath)) {
            const QStringList keys = iniSettings.allKeys();
            for (const QString& key : keys) {
                if (key == QLatin1String("connection/token")) {
                    continue;
                }
                confSettings.setValue(key, iniSettings.value(key));
            }
            confSettings.sync();
            if (confSettings.status() != QSettings::NoError) {
                iniMigratedOk = false;
            }
        }

        if (!iniToken.isEmpty() && loadToken().isEmpty()) {
            if (!saveToken(iniToken)) {
                iniMigratedOk = false;
            }
        }

        if (iniMigratedOk) {
            QFile::remove(iniPath);
        }
    }

    // Step 2: Migrate any legacy connection/token stored inside ccqtupon.conf into the dedicated
    // 0600 token file and strip it from ccqtupon.conf so future QSettings::sync() calls cannot
    // regress token file permissions.
    if (confSettings.contains(QStringLiteral("connection/token"))) {
        const QString confToken =
            confSettings.value(QStringLiteral("connection/token")).toString().trimmed();
        bool tokenSafe = true;
        if (!confToken.isEmpty() && loadToken().isEmpty()) {
            tokenSafe = saveToken(confToken);
        }
        if (tokenSafe) {
            confSettings.remove(QStringLiteral("connection/token"));
            confSettings.sync();
        }
    }
}

} // namespace ccqt
