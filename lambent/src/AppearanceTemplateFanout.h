// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "AppearanceSnapshot.h"

#include <QColor>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <memory>
#include <optional>

namespace PhosphorShellApp {

class AppearancePublisher;

/// Renders external application templates when the published appearance changes.
///
/// Subscribes to `AppearancePublisher::changed`, converts the committed color
/// roles into a token map, and runs `PhosphorTheme::TemplateFanout::run` on
/// `QThreadPool::globalInstance()`. A single coalescing worker serializes
/// writes per instance without blocking the UI thread.
class AppearanceTemplateFanout final : public QObject
{
    Q_OBJECT

public:
    explicit AppearanceTemplateFanout(AppearancePublisher* publisher, QObject* parent = nullptr);
    AppearanceTemplateFanout(AppearancePublisher* publisher, QString manifestPath, QObject* parent = nullptr);
    ~AppearanceTemplateFanout() override;

    [[nodiscard]] QString manifestPath() const;
    void setManifestPath(QString manifestPath);

    /// Runs template fan-out for the current published snapshot if present.
    void sync();

Q_SIGNALS:
    void fanoutFinished(int writtenCount, const QStringList& errors);

private:
    struct FanoutState;

    void onAppearanceChanged();
    void dispatch(const AppearanceSnapshot& snapshot);

    QPointer<AppearancePublisher> m_publisher;
    QString m_manifestPath;
    std::shared_ptr<FanoutState> m_state;
    std::optional<QMap<QString, QColor>> m_lastRoles;
    bool m_lastDark = true;
};

} // namespace PhosphorShellApp
