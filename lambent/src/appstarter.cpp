// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "AppStarter.h"

#include <QLoggingCategory>
#include <QPromise>
#include <QTimer>

#include <algorithm>
#include <memory>
#include <utility>

namespace {
Q_LOGGING_CATEGORY(lcStarter, "phosphorshell.launcher")
} // namespace

namespace PhosphorShellApp {

using PhosphorShellLauncher::AppsProvider;
using PhosphorShellLauncher::DesktopEntry;
using PhosphorShellLauncher::LaunchOptions;
using PhosphorShellLauncher::StartError;

AppStarter::AppStarter(TokenSource tokens, LaunchOptions options, QObject* parent)
    : QObject(parent)
    , m_tokens(std::move(tokens))
    , m_options{.activationToken = {},
                .terminalCommand = std::move(options.terminalCommand),
                .removedVariables = std::move(options.removedVariables)}
{
}

AppStarter::~AppStarter()
{
    for (Waiting& waiting : m_waiting) {
        waiting.request.cancel();
    }
}

const LaunchOptions& AppStarter::options() const
{
    return m_options;
}

void AppStarter::setTokenTimeout(std::chrono::milliseconds timeout)
{
    m_timeout = timeout;
}

quint64 AppStarter::start(const DesktopEntry& entry)
{
    const auto same = std::ranges::find_if(m_waiting, [&entry](const Waiting& waiting) {
        return waiting.entry.id == entry.id && waiting.entry.exec == entry.exec && waiting.entry.path == entry.path
            && !waiting.app;
    });
    if (same != m_waiting.end()) {
        return same->number;
    }
    const quint64 number = ++m_lastNumber;
    Waiting& waiting = m_waiting.emplace_back();
    waiting.number = number;
    waiting.entry = entry;
    waiting.request = m_tokens ? m_tokens(entry.id) : QFuture<QString>();
    // The answers can come inside this call or the dispatch of a Wayland event. They count from the event loop.
    if (waiting.request.isFinished()) {
        // No compositor gives tokens here.
        waiting.token = waiting.request.resultCount() > 0 ? waiting.request.result() : QString();
    } else {
        waiting.request.then(this, [this, number](const QString& token) {
            QMetaObject::invokeMethod(
                this,
                [this, number, token] {
                    setToken(number, token);
                },
                Qt::QueuedConnection);
        });
        QTimer::singleShot(m_timeout, this, [this, number] {
            setToken(number, {});
        });
    }
    AppsProvider::prepare(entry, m_options).then(this, [this, number](const LookUp& result) {
        QMetaObject::invokeMethod(
            this,
            [this, number, result] {
                setLookUp(number, result);
            },
            Qt::QueuedConnection);
    });
    return number;
}

QFuture<QString> AppStarter::requestToken(const QString& appId)
{
    const auto answer = std::make_shared<QPromise<QString>>();
    answer->start();
    QFuture<QString> request = m_tokens ? m_tokens(appId) : QtFuture::makeReadyValueFuture(QString());
    const auto finish = [this, answer, request](const QString& token) {
        // The answer can come inside the dispatch of a Wayland event. It counts from the event loop.
        QMetaObject::invokeMethod(
            this,
            [answer, request = request, token]() mutable {
                if (!answer->future().isFinished()) {
                    answer->addResult(token);
                    answer->finish();
                    request.cancel();
                }
            },
            Qt::QueuedConnection);
    };
    request.then(this, finish);
    QTimer::singleShot(m_timeout, this, [finish] {
        finish({});
    });
    return answer->future();
}

void AppStarter::cancel(quint64 number)
{
    const auto it = std::ranges::find(m_waiting, number, &Waiting::number);
    if (it != m_waiting.end() && !it->app) {
        it->request.cancel();
        m_waiting.erase(it);
    }
}

void AppStarter::setToken(quint64 number, const QString& token)
{
    const auto it = std::ranges::find(m_waiting, number, &Waiting::number);
    if (it == m_waiting.end() || it->token) {
        return;
    }
    it->token = token;
    // After the time limit, the request ends here, and a late answer goes nowhere.
    it->request.cancel();
    if (it->app) {
        finish(it);
    }
}

void AppStarter::setLookUp(quint64 number, const LookUp& result)
{
    const auto it = std::ranges::find(m_waiting, number, &Waiting::number);
    if (it == m_waiting.end()) {
        return;
    }
    bool canStart = result.has_value();
    if (!canStart) {
        qCWarning(lcStarter) << "cannot start" << it->entry.id << ":" << result.error().reason;
        it->request.cancel();
        m_waiting.erase(it);
        Q_EMIT ended(number, result.error().error);
    } else {
        it->app = *result;
        if (it->token) {
            canStart = finish(it);
        }
    }
    Q_EMIT lookedUp(number, canStart);
}

bool AppStarter::finish(std::list<Waiting>::iterator it)
{
    const Waiting waiting = std::move(*it);
    m_waiting.erase(it);
    const auto started = waiting.app->start(*waiting.token);
    if (!started) {
        qCWarning(lcStarter) << "cannot start" << waiting.entry.id << ":" << started.error();
    }
    Q_EMIT ended(waiting.number, started ? std::nullopt : std::optional(StartError::OtherError));
    return started.has_value();
}

} // namespace PhosphorShellApp
