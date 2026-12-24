// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "AppearanceDBusService.h"

#include "AppearancePublisher.h"
#include "AppearanceSnapshot.h"

#include <QColor>
#include <QDBusError>
#include <QJsonDocument>
#include <QLoggingCategory>

#include <utility>

Q_LOGGING_CATEGORY(lcAppearanceDBus, "phosphorshell.appearance.dbus")

namespace PhosphorShellApp {

AppearanceDBusService::AppearanceDBusService(AppearancePublisher* publisher, QObject* parent)
    : AppearanceDBusService(publisher, QDBusConnection::sessionBus(), QString::fromLatin1(kDefaultServiceName), parent)
{
}

AppearanceDBusService::AppearanceDBusService(AppearancePublisher* publisher, QDBusConnection connection,
                                             QString serviceName, QObject* parent)
    : QObject(parent)
    , m_publisher(publisher)
    , m_connection(std::move(connection))
    , m_serviceName(std::move(serviceName))
    , m_paletteJson(QStringLiteral("{}"))
{
    updateFromPublisher(false);
    if (m_publisher) {
        connect(m_publisher, &AppearancePublisher::changed, this, [this] {
            updateFromPublisher(true);
        });
    }
}

AppearanceDBusService::~AppearanceDBusService()
{
    unregisterServiceInternal(false);
}

QDBusConnection AppearanceDBusService::connection() const
{
    return m_connection;
}

QString AppearanceDBusService::serviceName() const
{
    return m_serviceName;
}

bool AppearanceDBusService::registerService()
{
    if (m_registered) {
        return true;
    }
    if (!m_connection.isConnected()) {
        qCWarning(lcAppearanceDBus) << "D-Bus connection is not open. Appearance D-Bus service stays inert.";
        return false;
    }
    const QString objectPath = QString::fromLatin1(kObjectPath);
    if (!m_connection.registerObject(
            objectPath, this, QDBusConnection::ExportScriptableSlots | QDBusConnection::ExportScriptableSignals)) {
        qCWarning(lcAppearanceDBus) << "Could not register D-Bus object" << objectPath
                                    << m_connection.lastError().message();
        return false;
    }
    if (!m_serviceName.isEmpty() && !m_connection.registerService(m_serviceName)) {
        qCWarning(lcAppearanceDBus) << "Could not register D-Bus service" << m_serviceName
                                    << m_connection.lastError().message();
        m_connection.unregisterObject(objectPath);
        return false;
    }
    m_registered = true;
    Q_EMIT registeredChanged();
    return true;
}

void AppearanceDBusService::unregisterService()
{
    unregisterServiceInternal(true);
}

void AppearanceDBusService::unregisterServiceInternal(bool emitSignals)
{
    if (!m_registered) {
        return;
    }
    const QPointer<AppearanceDBusService> guard(this);
    QDBusConnection conn = m_connection;
    const QString serviceName = m_serviceName;

    m_connection.unregisterObject(QString::fromLatin1(kObjectPath));
    m_registered = false;
    if (emitSignals) {
        Q_EMIT registeredChanged();
    }
    if (!serviceName.isEmpty() && (!guard || !guard->m_registered)) {
        conn.unregisterService(serviceName);
    }
}

QString AppearanceDBusService::Mode() const
{
    return m_mode;
}

int AppearanceDBusService::FocusStop() const
{
    return m_focusStop;
}

QVariantMap AppearanceDBusService::Colors() const
{
    return m_colors;
}

QString AppearanceDBusService::PaletteJson() const
{
    return m_paletteJson;
}

void AppearanceDBusService::updateFromPublisher(bool emitSignal)
{
    QString nextMode;
    int nextFocusStop = -1;
    QVariantMap nextColors;
    QString nextPaletteJson = QStringLiteral("{}");

    if (m_publisher && m_publisher->snapshot()) {
        const AppearanceSnapshot& snapshot = *m_publisher->snapshot();
        nextMode = snapshot.dark ? QStringLiteral("dark") : QStringLiteral("light");
        nextFocusStop = snapshot.focusStop;
        for (auto it = snapshot.roles.cbegin(); it != snapshot.roles.cend(); ++it) {
            if (it.value().isValid()) {
                nextColors.insert(it.key(), it.value().toRgb().name(QColor::HexRgb));
            }
        }
        nextPaletteJson =
            QString::fromUtf8(QJsonDocument(Appearance::colorsToJson(snapshot)).toJson(QJsonDocument::Compact));
    }

    if (nextMode == m_mode && nextFocusStop == m_focusStop && nextColors == m_colors
        && nextPaletteJson == m_paletteJson) {
        return;
    }

    m_mode = std::move(nextMode);
    m_focusStop = nextFocusStop;
    m_colors = std::move(nextColors);
    m_paletteJson = std::move(nextPaletteJson);

    if (emitSignal && m_registered) {
        Q_EMIT PaletteChanged(m_mode, m_colors);
    }
}

} // namespace PhosphorShellApp
