// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "AppearanceSnapshot.h"

#include <QColor>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QString>

#include <functional>

namespace PhosphorTheme {
class AppearanceStore;
}

namespace PhosphorShellApp {

class AppearancePublisher;

/// Publishes the appearance store: after each change of the store, the
/// publisher gets the snapshot that Appearance::nextSnapshot() gives. The
/// roles are converted only when the store says that they changed.
class AppearanceFeed : public QObject
{
    Q_OBJECT
public:
    /// The family that the shell shows for the family that the user selected,
    /// which can be empty or not installed.
    using FontInUse = std::function<QString(const QString& selected)>;

    /// `store` and `publisher` outlive the feed. With no `fontInUse`, the
    /// feed publishes the family of the store.
    AppearanceFeed(PhosphorTheme::AppearanceStore* store, AppearancePublisher* publisher, FontInUse fontInUse = {},
                   QObject* parent = nullptr);

    /// Stops the feed and withdraws the published appearance, for a clean
    /// shutdown.
    void stop();

private:
    void readRoles();
    void sync();
    QMap<QString, QColor> m_roles;
    bool m_dark = true;
    FontInUse m_fontInUse;
    QPointer<PhosphorTheme::AppearanceStore> m_store;
    QPointer<AppearancePublisher> m_publisher;
};

} // namespace PhosphorShellApp
