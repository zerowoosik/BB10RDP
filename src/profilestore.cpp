#include "profilestore.hpp"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QSettings>
#include <QTextStream>
#include <QVariantMap>

namespace
{
    const char* kOrganization = "BB10RDP";
    const char* kApplication = "BB10RDP";
    const char* kProfilesKey = "profiles";
    const char* kLogDir = "/accounts/1000/shared/misc/BB10RDP";
    const char* kLogFile = "BB10RDP-debug.log";
    const char* kProfileFile = "BB10RDP-profiles.ini";

    QString mapString(const QVariantMap& map, const char* key, const QString& fallback = QString())
    {
        return map.value(QString::fromLatin1(key), fallback).toString();
    }

    QString sharedSettingsPath()
    {
        QDir dir(QString::fromLatin1(kLogDir));
        if (!dir.exists()) {
            dir.mkpath(QLatin1String("."));
        }
        return dir.filePath(QString::fromLatin1(kProfileFile));
    }

    QVariantList readProfiles(QSettings* settings)
    {
        QVariantList profiles;
        if (!settings) {
            return profiles;
        }

        const int count = settings->beginReadArray(QLatin1String(kProfilesKey));
        for (int i = 0; i < count; ++i) {
            settings->setArrayIndex(i);

            QVariantMap profile;
            profile.insert(QLatin1String("name"), settings->value(QLatin1String("name")).toString());
            profile.insert(QLatin1String("host"), settings->value(QLatin1String("host")).toString());
            profile.insert(QLatin1String("port"), settings->value(QLatin1String("port"), QLatin1String("3389")).toString());
            profile.insert(QLatin1String("username"), settings->value(QLatin1String("username")).toString());
            profile.insert(QLatin1String("domain"), settings->value(QLatin1String("domain")).toString());
            profile.insert(QLatin1String("password"), settings->value(QLatin1String("password")).toString());
            profile.insert(QLatin1String("width"), settings->value(QLatin1String("width"), QLatin1String("720")).toString());
            profile.insert(QLatin1String("height"), settings->value(QLatin1String("height"), QLatin1String("720")).toString());
            profile.insert(QLatin1String("scale"), settings->value(QLatin1String("scale"), QLatin1String("150")).toString());
            profiles.append(profile);
        }
        settings->endArray();
        return profiles;
    }

    void writeProfiles(QSettings* settings, const QVariantList& profiles)
    {
        if (!settings) {
            return;
        }

        settings->remove(QLatin1String(kProfilesKey));
        settings->beginWriteArray(QLatin1String(kProfilesKey));
        for (int i = 0; i < profiles.size(); ++i) {
            const QVariantMap profile = profiles.at(i).toMap();
            settings->setArrayIndex(i);
            settings->setValue(QLatin1String("name"), mapString(profile, "name"));
            settings->setValue(QLatin1String("host"), mapString(profile, "host"));
            settings->setValue(QLatin1String("port"), mapString(profile, "port", QLatin1String("3389")));
            settings->setValue(QLatin1String("username"), mapString(profile, "username"));
            settings->setValue(QLatin1String("domain"), mapString(profile, "domain"));
            settings->setValue(QLatin1String("password"), mapString(profile, "password"));
            settings->setValue(QLatin1String("width"), mapString(profile, "width", QLatin1String("720")));
            settings->setValue(QLatin1String("height"), mapString(profile, "height", QLatin1String("720")));
            settings->setValue(QLatin1String("scale"), mapString(profile, "scale", QLatin1String("150")));
        }
        settings->endArray();
        settings->sync();
    }
}

ProfileStore::ProfileStore(QObject* parent)
    : QObject(parent)
{
}

QVariantList ProfileStore::loadProfiles() const
{
    QSettings sharedSettings(sharedSettingsPath(), QSettings::IniFormat);
    QVariantList profiles = readProfiles(&sharedSettings);

    if (profiles.isEmpty()) {
        QSettings legacySettings(kOrganization, kApplication);
        profiles = readProfiles(&legacySettings);
        if (!profiles.isEmpty()) {
            writeProfiles(&sharedSettings, profiles);
            log(QString(QLatin1String("profiles_migrated_to_shared count=%1 path=%2"))
                .arg(profiles.size())
                .arg(sharedSettings.fileName()));
        }
    }

    log(QString(QLatin1String("profiles_loaded count=%1 path=%2 status=%3"))
        .arg(profiles.size())
        .arg(sharedSettings.fileName())
        .arg(sharedSettings.status()));
    return profiles;
}

void ProfileStore::saveProfiles(const QVariantList& profiles)
{
    QSettings sharedSettings(sharedSettingsPath(), QSettings::IniFormat);
    writeProfiles(&sharedSettings, profiles);

    QSettings legacySettings(kOrganization, kApplication);
    writeProfiles(&legacySettings, profiles);

    log(QString(QLatin1String("profiles_saved count=%1 shared_status=%2 legacy_status=%3 path=%4"))
        .arg(profiles.size())
        .arg(sharedSettings.status())
        .arg(legacySettings.status())
        .arg(sharedSettings.fileName()));
}

void ProfileStore::log(const QString& message) const
{
    if (!debugLoggingEnabled()) {
        return;
    }

    QDir dir(QString::fromLatin1(kLogDir));
    if (!dir.exists() && !dir.mkpath(QLatin1String("."))) {
        return;
    }

    QFile file(dir.filePath(QString::fromLatin1(kLogFile)));
    if (!file.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
        return;
    }

    QTextStream stream(&file);
    stream << QDateTime::currentDateTime().toString(QLatin1String("yyyy-MM-dd hh:mm:ss"))
           << QLatin1String(" ")
           << message
           << QLatin1String("\n");
}

bool ProfileStore::debugLoggingEnabled() const
{
    return true;
}
