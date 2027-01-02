// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorShellLauncher/AppsProvider.h>
#include <PhosphorShellLauncher/DesktopEntry.h>
#include <PhosphorShellLauncher/PreparedStart.h>

#include <QFuture>
#include <QObject>
#include <QString>

#include <chrono>
#include <expected>
#include <functional>
#include <list>
#include <optional>

namespace PhosphorShellApp {

/// Starts the apps of the launcher, the dock and the bar, and gives the desktop what its starts need. It is the one
/// owner of what each start needs: the terminal, the variables that no app gets, and the source of the activation
/// tokens. With a token, the compositor lets the new window take the focus. The look-up of the program is in another
/// thread, so a disk that does not answer does not hold the shell.
class AppStarter : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(AppStarter)

public:
    /// Asks the compositor for a token for an app. The result is an empty text when there is none.
    using TokenSource = std::function<QFuture<QString>(const QString& appId)>;

    /// How long a start waits for its token. After that, the app starts without one.
    static constexpr std::chrono::milliseconds kTokenTimeout{1500};

    /// `tokens` gives the token of the last click or key. The token in `options` does not count.
    explicit AppStarter(TokenSource tokens, PhosphorShellLauncher::LaunchOptions options = {},
                        QObject* parent = nullptr);
    /// An app that still waits does not start.
    ~AppStarter() override;

    /// The same for each start, with no token.
    [[nodiscard]] const PhosphorShellLauncher::LaunchOptions& options() const;
    /// Before the first start.
    void setTokenTimeout(std::chrono::milliseconds timeout);

    /// Starts an app as soon as its program is found and its token is there. The result is the number of the start, and
    /// lookedUp() always comes later. An app whose look-up still runs keeps its number, and starts one time. The same
    /// app with another command or folder is another start.
    quint64 start(const PhosphorShellLauncher::DesktopEntry& entry);
    /// A token for a start that another class does. The future always ends, after the time limit with an empty text.
    [[nodiscard]] QFuture<QString> requestToken(const QString& appId);
    /// Drops a start whose look-up still runs. Later, the app starts all the same.
    void cancel(quint64 number);

Q_SIGNALS:
    /// The look-up of a start has ended. When @p canStart is false, the app does not start, and the log has the reason.
    void lookedUp(quint64 number, bool canStart);
    /// The start is over, and the app runs when there is no @p error. It comes one time for each start that nobody
    /// canceled, before or after lookedUp().
    void ended(quint64 number, std::optional<PhosphorShellLauncher::StartError> error);

private:
    struct Waiting
    {
        quint64 number = 0;
        PhosphorShellLauncher::DesktopEntry entry;
        QFuture<QString> request;
        std::optional<QString> token;
        std::optional<PhosphorShellLauncher::PreparedStart> app;
    };
    using LookUp = std::expected<PhosphorShellLauncher::PreparedStart, PhosphorShellLauncher::StartFailure>;

    void setToken(quint64 number, const QString& token);
    void setLookUp(quint64 number, const LookUp& result);
    /// Ends the wait, and starts the app. False when the system refuses it.
    bool finish(std::list<Waiting>::iterator it);

    TokenSource m_tokens;
    const PhosphorShellLauncher::LaunchOptions m_options;
    std::chrono::milliseconds m_timeout = kTokenTimeout;
    quint64 m_lastNumber = 0;
    std::list<Waiting> m_waiting;
};

} // namespace PhosphorShellApp
