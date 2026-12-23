// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "AppearanceTemplateFanout.h"

#include "AppearancePublisher.h"

#include <PhosphorTheme/TemplateFanout.h>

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

struct AppearanceTemplateFanout::FanoutState
{
    std::mutex mutex;
    AppearanceTemplateFanout* owner = nullptr;
    QVariantMap pendingTokens;
    QString pendingManifestPath;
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

    if (m_manifestPath.isEmpty() || !QFileInfo::exists(m_manifestPath)) {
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
            {
                std::scoped_lock lock(state->mutex);
                if (state->cancelled || !state->hasPending) {
                    state->workerRunning = false;
                    return;
                }
                runTokens = std::move(state->pendingTokens);
                runManifestPath = std::move(state->pendingManifestPath);
                state->hasPending = false;
            }

            const PhosphorTheme::FanoutResult result = PhosphorTheme::TemplateFanout::run(runTokens, runManifestPath);

            {
                std::scoped_lock lock(state->mutex);
                if (!state->cancelled && state->owner != nullptr) {
                    QPointer<AppearanceTemplateFanout> owner(state->owner);
                    QMetaObject::invokeMethod(
                        state->owner,
                        [owner, writtenCount = result.rendered, errors = result.errors]() {
                            if (!owner) {
                                return;
                            }
                            if (!errors.isEmpty()) {
                                qCWarning(lcAppearanceFanout).noquote()
                                    << "Template fan-out finished with" << errors.size() << "error(s):" << errors;
                            }
                            Q_EMIT owner->fanoutFinished(writtenCount, errors);
                        },
                        Qt::QueuedConnection);
                }
            }
        }
    });
}

} // namespace PhosphorShellApp
