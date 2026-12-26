// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
//
// A power profile service on the private bus of a test, and a night light that
// changes no screen.
#pragma once

#include <PhosphorServiceNightLight/ColorTemperature.h>
#include <PhosphorServiceNightLight/GammaBackend.h>

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusVariant>
#include <QDBusVirtualObject>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>
#include <QVariantMap>

#include <utility>

namespace QuickSettingsTestSupport {
inline const QString powerService = QStringLiteral("org.freedesktop.UPower.PowerProfiles");
inline const QString powerPath = QStringLiteral("/org/freedesktop/UPower/PowerProfiles");
inline const QString propertiesInterface = QStringLiteral("org.freedesktop.DBus.Properties");

// power-profiles-daemon on the test's private bus.
class QuickSettingsFixture : public QDBusVirtualObject
{
public:
    explicit QuickSettingsFixture(QDBusConnection connection)
        : bus(std::move(connection))
    {
    }

    QDBusConnection bus;
    QString activeProfile = QStringLiteral("balanced");
    QStringList profiles{QStringLiteral("power-saver"), QStringLiteral("balanced"), QStringLiteral("performance")};
    QString degradation;
    QStringList profileWrites;
    bool refusePowerWrite = false;
    bool delayPowerWrites = false;
    bool delayPowerReads = false;
    QList<QDBusMessage> heldWrites;
    QList<QDBusMessage> heldReads;
    QList<QVariantMap> heldReadValues;

    QString introspect(const QString&) const override
    {
        return {};
    }

    QVariantMap powerValues() const
    {
        QList<QVariantMap> rows;
        for (const auto& id : profiles)
            rows.append({{QStringLiteral("Profile"), id}, {QStringLiteral("Driver"), QStringLiteral("fixture")}});
        return {{QStringLiteral("ActiveProfile"), activeProfile},
                {QStringLiteral("Profiles"), QVariant::fromValue(rows)},
                {QStringLiteral("PerformanceDegraded"), degradation}};
    }

    void changed()
    {
        auto message = QDBusMessage::createSignal(powerPath, propertiesInterface, QStringLiteral("PropertiesChanged"));
        message << powerService << QVariantMap{} << QStringList{};
        bus.send(message);
    }

    void finishPowerWrite(const QDBusMessage& message, bool refuse)
    {
        if (refuse) {
            bus.send(message.createErrorReply(QStringLiteral("org.freedesktop.DBus.Error.AccessDenied"),
                                              QStringLiteral("Fixture refused the profile")));
            return;
        }
        activeProfile = qvariant_cast<QDBusVariant>(message.arguments().at(2)).variant().toString();
        bus.send(message.createReply());
        changed();
    }

    bool handleMessage(const QDBusMessage& message, const QDBusConnection&) override
    {
        if (message.path() != powerPath)
            return false;
        if (message.interface() == propertiesInterface && message.member() == QLatin1String("GetAll")) {
            const auto values = powerValues();
            if (delayPowerReads) {
                message.setDelayedReply(true);
                heldReads.append(message);
                heldReadValues.append(values);
                return true;
            }
            bus.send(message.createReply(QVariantList{values}));
            return true;
        }
        if (message.member() == QLatin1String("Set")) {
            if (message.arguments().at(0).toString() != powerService
                || message.arguments().at(1).toString() != QLatin1String("ActiveProfile")) {
                bus.send(message.createErrorReply(QStringLiteral("org.freedesktop.DBus.Error.InvalidArgs"),
                                                  QStringLiteral("Unexpected profile property")));
                return true;
            }
            profileWrites.append(qvariant_cast<QDBusVariant>(message.arguments().at(2)).variant().toString());
            if (delayPowerWrites) {
                message.setDelayedReply(true);
                heldWrites.append(message);
            } else {
                finishPowerWrite(message, refusePowerWrite);
            }
            return true;
        }
        return false;
    }
};

// The night light's gamma backend, in memory: whether the compositor offers
// gamma control, and whether the night light holds the outputs.
class FakeGamma : public PhosphorServiceNightLight::GammaBackend
{
    Q_OBJECT

public:
    bool isAvailable() const override
    {
        return available;
    }
    void setActive(bool value) override
    {
        active = value;
    }
    void setWhitePoint(const PhosphorServiceNightLight::WhitePoint&) override
    {
    }
    void retry() override
    {
        ++retries;
    }
    void setAvailable(bool value)
    {
        available = value;
        Q_EMIT availableChanged();
    }

    bool available = true;
    bool active = false;
    int retries = 0;
};

inline QJsonObject savedSettings(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject{};
}
} // namespace QuickSettingsTestSupport
