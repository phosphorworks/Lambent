// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QDBusConnection>
#include <QList>
#include <QObject>
#include <QString>

namespace Lambent::ControlModule {

/// The apps that have an icon in the tray now.
///
/// It only reads the list of the shell. The class of the shell for this, StatusNotifierHost, takes over the service of
/// the tray when the shell stops, and a settings app must not have it.
class TrayApps final : public QObject
{
    Q_OBJECT

public:
    struct App
    {
        /// The name of the app in the settings of the shell.
        QString key;
        QString text;
        bool operator==(const App&) const = default;
    };

    explicit TrayApps(const QDBusConnection& bus, QObject* parent = nullptr);

    /// In the order of the tray. An app with two icons is there one time.
    [[nodiscard]] const QList<App>& apps() const;

Q_SIGNALS:
    void changed();

private Q_SLOTS:
    /// An icon came or went.
    void refresh(const QString& item);

private:
    void readItems(const QStringList& items);
    void take(QList<App> apps);

    QDBusConnection m_bus;
    QList<App> m_apps;
    /// Counts the reads, so that an old answer changes nothing.
    int m_read = 0;
};

} // namespace Lambent::ControlModule
