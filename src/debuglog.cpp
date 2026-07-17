#include "debuglog.hpp"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QTextStream>

namespace
{
    const char* kLogDir = "/accounts/1000/shared/misc/BB10RDP";
    const char* kLogFile = "BB10RDP-debug.log";
}

namespace bb10rdp
{

const char* sharedDataDir()
{
    return kLogDir;
}

bool debugLoggingEnabled()
{
    return true;
}

void debugLog(const QString& message)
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

}
