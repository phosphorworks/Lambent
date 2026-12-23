// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDBusConnection>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QVariantMap>

namespace PhosphorShellApp {

class AppearancePublisher;

/// Session D-Bus publisher for the committed shell appearance.
///
/// Exposes `org.phosphor_works.Appearance` at `/org/phosphor_works/Appearance`
/// for external applications and scripts. Readers query the active mode, focus
/// stop, color roles, and JSON wire payload, and subscribe to `PaletteChanged`.
/// Preview edits stay unpublished until committed through `AppearancePublisher`.
class AppearanceDBusService final : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.phosphor_works.Appearance")

public:
    static constexpr const char* kDefaultServiceName = "org.phosphor_works.Appearance";
    static constexpr const char* kObjectPath = "/org/phosphor_works/Appearance";
    static constexpr const char* kInterfaceName = "org.phosphor_works.Appearance";

    explicit AppearanceDBusService(AppearancePublisher* publisher, QObject* parent = nullptr);
    AppearanceDBusService(AppearancePublisher* publisher, QDBusConnection connection, QString serviceName,
                          QObject* parent = nullptr);
    ~AppearanceDBusService() override;

    [[nodiscard]] QDBusConnection connection() const;
    [[nodiscard]] QString serviceName() const;
    [[nodiscard]] bool isRegistered() const noexcept
    {
        return m_registered;
    }

    /// Registers `/org/phosphor_works/Appearance` and claims `serviceName`.
    /// Returns false with a warning if the bus is unavailable or taken.
    bool registerService();
    void unregisterService();

public Q_SLOTS:
    Q_SCRIPTABLE QString Mode() const;
    Q_SCRIPTABLE int FocusStop() const;
    Q_SCRIPTABLE QVariantMap Colors() const;
    Q_SCRIPTABLE QString PaletteJson() const;

Q_SIGNALS:
    Q_SCRIPTABLE void PaletteChanged(const QString& mode, const QVariantMap& colors);
    void registeredChanged();

private:
    void updateFromPublisher(bool emitSignal);
    void unregisterServiceInternal(bool emitSignals);

    QPointer<AppearancePublisher> m_publisher;
    QDBusConnection m_connection;
    QString m_serviceName;
    bool m_registered = false;
    QString m_mode;
    int m_focusStop = -1;
    QVariantMap m_colors;
    QString m_paletteJson;
};

} // namespace PhosphorShellApp
