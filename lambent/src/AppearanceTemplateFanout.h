// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "AppearanceSnapshot.h"

#include <PhosphorFsLoader/SettingsFile.h>

#include <QColor>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

#include <memory>
#include <optional>

namespace PhosphorFsLoader {
class SettingsFileWatcher;
}

namespace PhosphorShellApp {

class AppearancePublisher;

/// Renders external application templates when the published appearance changes.
///
/// Subscribes to `AppearancePublisher::changed`, converts the committed color
/// roles into a token map, and runs `PhosphorTheme::TemplateFanout::run` on
/// `QThreadPool::globalInstance()`. A single coalescing worker serializes
/// writes per instance without blocking the UI thread.
///
/// Without followFile(), each run reads the manifest. After followFile(), an
/// edit of the manifest renders the templates again, and each run uses the last
/// good manifest. A mistake in an edit gives one fileMistake(). A later change
/// of the colors renders with the same wrong entries, and only the log tells
/// them again.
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

    /// Follows the edits of the user in the manifest, and handles the file as it is now.
    void followFile();
    /// While held, for example in a locked session, the class does not take an edit, and tells no mistake.
    void setFileHeld(bool held);
    /// What is wrong in the manifest since the last edit.
    [[nodiscard]] const QList<PhosphorFsLoader::SettingsFileMistake>& mistakes() const;

Q_SIGNALS:
    /// A text for the user about a save with a mistake.
    void fileMistake(const QString& message);
    /// mistakes() can have another content.
    void mistakesChanged();
    void fanoutFinished(int writtenCount, const QStringList& errors);

private:
    struct FanoutState;

    void onAppearanceChanged();
    void dispatch(const AppearanceSnapshot& snapshot);
    void onFanoutFinished(int writtenCount, const QStringList& errors, int revision);
    void onFileRead(const QJsonObject& manifest);
    void onFileRemoved();
    void tellWrongEntries();
    void setMistakes(QList<PhosphorFsLoader::SettingsFileMistake> mistakes);
    void onFileMistake(const PhosphorFsLoader::SettingsFileMistake& mistake);

    QPointer<AppearancePublisher> m_publisher;
    QString m_manifestPath;
    std::shared_ptr<FanoutState> m_state;
    std::optional<QMap<QString, QColor>> m_lastRoles;
    bool m_lastDark = true;
    std::unique_ptr<PhosphorFsLoader::SettingsFileWatcher> m_watcher;
    QList<PhosphorFsLoader::SettingsFileMistake> m_mistakes;
    /// The last good manifest of the watch.
    std::optional<QJsonObject> m_manifest;
    /// The number of the last edit. A run of an earlier one tells nothing about the file as it is now.
    int m_revision = 0;
    /// The last edit has no message yet. The first run with it tells its wrong entries.
    bool m_isUntold = false;
    bool m_isHeld = false;
};

} // namespace PhosphorShellApp
