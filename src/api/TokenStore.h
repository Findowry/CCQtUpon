#pragma once

#include <QString>

namespace ccqt {

class TokenStore {
public:
    static QString tokenFilePath();
    static QString loadToken();
    static bool saveToken(const QString& token);
    static void removeToken();

    // One-time migration: moves legacy ccqtupon.ini settings into ccqtupon.conf,
    // moves any legacy connection/token into the dedicated 0600 token file,
    // strips connection/token from ccqtupon.conf, and removes the obsolete .ini file.
    static void migrateLegacySettingsAndToken();
};

} // namespace ccqt
