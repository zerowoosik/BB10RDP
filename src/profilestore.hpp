#ifndef ProfileStore_HPP_
#define ProfileStore_HPP_

#include <QObject>
#include <QVariantList>

class ProfileStore : public QObject
{
    Q_OBJECT

public:
    explicit ProfileStore(QObject* parent = 0);

    Q_INVOKABLE QVariantList loadProfiles() const;
    Q_INVOKABLE void saveProfiles(const QVariantList& profiles);
    Q_INVOKABLE void log(const QString& message) const;
    Q_INVOKABLE bool debugLoggingEnabled() const;
};

#endif
