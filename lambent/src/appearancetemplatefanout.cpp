// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "AppearanceTemplateFanout.h"

#include "AppearancePublisher.h"

#include <PhosphorFsLoader/SettingsFileWatcher.h>
#include <PhosphorTheme/TemplateFanout.h>

#include <QDir>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QMetaObject>
#include <QPointer>
#include <QThreadPool>
#include <QVariantMap>

#include <mutex>
#include <utility>

Q_LOGGING_CATEGORY(lcAppearanceFanout, "phosphorshell.appearance.fanout")

namespace PhosphorShellApp {

using PhosphorFsLoader::SettingsFallback;
using PhosphorFsLoader::SettingsFileMistake;
using PhosphorFsLoader::SettingsFileWatcher;

struct AppearanceTemplateFanout::FanoutState
{
    std::mutex mutex;
    AppearanceTemplateFanout* owner = nullptr;
    QVariantMap pendingTokens;
    QString pendingManifestPath;
    /// The manifest of the watch. Without one, the run reads the file.
    std::optional<QJsonObject> pendingManifest;
    int pendingRevision = 0;
    bool hasPending = false;
    bool workerRunning = false;
    bool cancelled = false;
};

AppearanceTemplateFanout::AppearanceTemplateFanout(AppearancePublisher* publisher, QObject* parent)
    : AppearanceTemplateFanout(publisher, PhosphorTheme::TemplateFanout::defaultManifestPath(), parent)
{
}

AppearanceTemplateFanout::AppearanceTemplateFanout(AppearancePublisher* publisher, QString manifestPath,
                                                   QObject* parent)
    : QObject(parent)
    , m_publisher(publisher)
    , m_manifestPath(std::move(manifestPath))
    , m_state(std::make_shared<FanoutState>())
{
    m_state->owner = this;
    if (m_publisher) {
        if (const auto& snapshot = m_publisher->snapshot()) {
            m_lastRoles = snapshot->roles;
            m_lastDark = snapshot->dark;
        }
        connect(m_publisher, &AppearancePublisher::changed, this, &AppearanceTemplateFanout::onAppearanceChanged);
    }
}

AppearanceTemplateFanout::~AppearanceTemplateFanout()
{
    if (m_state) {
        std::scoped_lock lock(m_state->mutex);
        m_state->cancelled = true;
        m_state->owner = nullptr;
        m_state->hasPending = false;
        m_state->pendingTokens.clear();
        m_state->pendingManifestPath.clear();
    }
}

QString AppearanceTemplateFanout::manifestPath() const
{
    return m_manifestPath;
}

void AppearanceTemplateFanout::setManifestPath(QString manifestPath)
{
    if (m_manifestPath == manifestPath) {
        return;
    }
    m_manifestPath = std::move(manifestPath);
    m_lastRoles.reset();
    setMistakes({});
    m_manifest.reset();
    m_isUntold = false;
    ++m_revision;
    if (m_watcher) {
        m_watcher.reset();
        followFile();
    }
}

void AppearanceTemplateFanout::followFile()
{
    if (m_manifestPath.isEmpty() || m_watcher) {
        return;
    }
    m_watcher = std::make_unique<SettingsFileWatcher>(m_manifestPath);
    connect(m_watcher.get(), &SettingsFileWatcher::settingsRead, this, &AppearanceTemplateFanout::onFileRead);
    connect(m_watcher.get(), &SettingsFileWatcher::fileRemoved, this, &AppearanceTemplateFanout::onFileRemoved);
    connect(m_watcher.get(), &SettingsFileWatcher::mistakeFound, this, &AppearanceTemplateFanout::onFileMistake);
    m_watcher->setHeld(m_isHeld);
    m_watcher->recheck();
}

void AppearanceTemplateFanout::setFileHeld(bool held)
{
    m_isHeld = held;
    if (m_watcher) {
        m_watcher->setHeld(held);
    }
    // A run that ended in the hold can have wrong entries to tell.
    tellWrongEntries();
}

const QList<SettingsFileMistake>& AppearanceTemplateFanout::mistakes() const
{
    return m_mistakes;
}

void AppearanceTemplateFanout::setMistakes(QList<SettingsFileMistake> mistakes)
{
    if (m_mistakes.isEmpty() && mistakes.isEmpty()) {
        return;
    }
    m_mistakes = std::move(mistakes);
    Q_EMIT mistakesChanged();
}

void AppearanceTemplateFanout::onFileRead(const QJsonObject& manifest)
{
    if (const QString reason = PhosphorTheme::TemplateFanout::manifestMistake(manifest); !reason.isEmpty()) {
        ++m_revision;
        m_isUntold = false;
        setMistakes({{0, reason}});
        Q_EMIT fileMistake(PhosphorFsLoader::settingsFileMessage(
            m_manifestPath, QStringList{reason}, m_manifest ? SettingsFallback::Current : SettingsFallback::Defaults));
        return;
    }
    ++m_revision;
    setMistakes({});
    m_isUntold = true;
    m_manifest = manifest;
    sync();
}

void AppearanceTemplateFanout::onFileRemoved()
{
    ++m_revision;
    setMistakes({});
    m_isUntold = false;
    m_manifest.reset();
}

void AppearanceTemplateFanout::onFileMistake(const SettingsFileMistake& mistake)
{
    ++m_revision;
    m_isUntold = false;
    setMistakes({mistake});
    Q_EMIT fileMistake(PhosphorFsLoader::settingsFileMessage(
        m_manifestPath, mistake, m_manifest ? SettingsFallback::Current : SettingsFallback::Defaults));
}

void AppearanceTemplateFanout::onFanoutFinished(int writtenCount, const QStringList& errors, int revision)
{
    if (!errors.isEmpty()) {
        qCWarning(lcAppearanceFanout).noquote()
            << "Template fan-out finished with" << errors.size() << "error(s):" << errors;
    }
    // Only the first run after an edit tells about the file. A later one can also run with the manifest from before
    // a mistake.
    if (m_isUntold && revision == m_revision) {
        QList<SettingsFileMistake> mistakes;
        for (const QString& error : errors) {
            mistakes.append({0, error});
        }
        setMistakes(std::move(mistakes));
        if (m_mistakes.isEmpty()) {
            m_isUntold = false;
        }
        tellWrongEntries();
    }
    Q_EMIT fanoutFinished(writtenCount, errors);
}

void AppearanceTemplateFanout::tellWrongEntries()
{
    if (m_isHeld || !m_isUntold || m_mistakes.isEmpty()) {
        return;
    }
    m_isUntold = false;
    QStringList reasons;
    for (const SettingsFileMistake& mistake : m_mistakes) {
        reasons.append(mistake.reason);
    }
    Q_EMIT fileMistake(PhosphorFsLoader::settingsFileMessage(m_manifestPath, reasons, SettingsFallback::LeftOut));
}

void AppearanceTemplateFanout::sync()
{
    m_lastRoles.reset();
    onAppearanceChanged();
}

void AppearanceTemplateFanout::onAppearanceChanged()
{
    if (!m_publisher || !m_publisher->snapshot()) {
        m_lastRoles.reset();
        return;
    }

    const AppearanceSnapshot& snapshot = *m_publisher->snapshot();
    if (m_lastRoles && *m_lastRoles == snapshot.roles && m_lastDark == snapshot.dark) {
        return;
    }

    if (m_watcher ? !m_manifest : m_manifestPath.isEmpty() || !QFileInfo::exists(m_manifestPath)) {
        m_lastRoles.reset();
        return;
    }

    m_lastRoles = snapshot.roles;
    m_lastDark = snapshot.dark;
    dispatch(snapshot);
}

void AppearanceTemplateFanout::dispatch(const AppearanceSnapshot& snapshot)
{
    QVariantMap tokens;
    for (auto it = snapshot.roles.cbegin(); it != snapshot.roles.cend(); ++it) {
        if (it.value().isValid()) {
            tokens.insert(it.key(), it.value().toRgb());
        }
    }
    if (tokens.isEmpty()) {
        return;
    }

    bool startWorker = false;
    {
        std::scoped_lock lock(m_state->mutex);
        if (m_state->cancelled) {
            return;
        }
        m_state->pendingTokens = std::move(tokens);
        m_state->pendingManifestPath = m_manifestPath;
        m_state->hasPending = true;
        m_state->pendingManifest = m_manifest;
        m_state->pendingRevision = m_revision;
        if (!m_state->workerRunning) {
            m_state->workerRunning = true;
            startWorker = true;
        }
    }

    if (!startWorker) {
        return;
    }

    std::shared_ptr<FanoutState> state = m_state;
    QThreadPool::globalInstance()->start([state = std::move(state)]() {
        for (;;) {
            QVariantMap runTokens;
            QString runManifestPath;
            std::optional<QJsonObject> runManifest;
            int revision = 0;
            {
                std::scoped_lock lock(state->mutex);
                if (state->cancelled || !state->hasPending) {
                    state->workerRunning = false;
                    return;
                }
                runTokens = std::move(state->pendingTokens);
                runManifestPath = std::move(state->pendingManifestPath);
                state->hasPending = false;
                runManifest = std::exchange(state->pendingManifest, std::nullopt);
                revision = state->pendingRevision;
            }

            const PhosphorTheme::FanoutResult result = runManifest
                ? PhosphorTheme::TemplateFanout::run(runTokens, *runManifest,
                                                     QDir(QFileInfo(runManifestPath).absolutePath()))
                : PhosphorTheme::TemplateFanout::run(runTokens, runManifestPath);

            {
                std::scoped_lock lock(state->mutex);
                if (!state->cancelled && state->owner != nullptr) {
                    QPointer<AppearanceTemplateFanout> owner(state->owner);
                    QMetaObject::invokeMethod(
                        state->owner,
                        [owner, writtenCount = result.rendered, errors = result.errors, revision]() {
                            if (owner) {
                                owner->onFanoutFinished(writtenCount, errors, revision);
                            }
                        },
                        Qt::QueuedConnection);
                }
            }
        }
    });
}

} // namespace PhosphorShellApp
