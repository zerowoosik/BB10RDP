#ifndef DEBUGLOG_HPP_
#define DEBUGLOG_HPP_

#include <QString>

namespace bb10rdp
{
    // Shared directory used for debug logs and the shared profile store file.
    const char* sharedDataDir();

    bool debugLoggingEnabled();
    void debugLog(const QString& message);
}

#endif
