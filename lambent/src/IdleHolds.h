// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDBusConnection>
#include <QList>
#include <QObject>
#include <QString>
#include <QTimer>

#include <chrono>
#include <expected>
#include <functional>
#include <memory>
#include <vector>

namespace PhosphorShellApp {

class IdleController;
class PhosphorLiveController;

/// Everything of the shell that keeps the session awake: the apps of the
/// Inhibit portal, the commands and the switch of the user (KeepAwakeController).
///
/// The compositor and the shell can both have idle timers, so each hold stops
/// both. At the compositor it is a hold of Phosphor (`session.inhibitIdle`),
/// which ends with the connection, so the shell asks again after a reconnect.
/// Another compositor gets `Inhibit` of `org.freedesktop.ScreenSaver`.
class IdleHolds final : public QObject
{
    Q_OBJECT
public:
    /// The idle functions of Phosphor. All of them are empty without Phosphor.
    struct Phosphor
    {
        /// Phosphor is the compositor, also while there is no connection.
        std::function<bool()> isCompositor;
        std::function<bool()> isConnected;
        /// Gives the ID, or the message of an error. It gives nothing when the
        /// connection closes first, because the hold ends with it.
        std::function<void(const QString& reason, std::function<void(std::expected<QString, QString>)> done)> inhibit;
        std::function<void(const QString& id)> release;
    };
    enum class Source {
        Command,
        Portal,
        KeepAwake,
    };
    struct Request
    {
        QString app;
        QString reason;
        Source source = Source::Command;
        /// 0: no limit.
        std::chrono::milliseconds duration{0};
    };
    struct Hold
    {
        QString id;
        QString app;
        QString reason;
        Source source;
    };
    /// The ID when the hold works, or the message of an error.
    using Answer = std::move_only_function<void(std::expected<QString, QString>)>;

    /// How long Phosphor can take for an answer to a command.
    static constexpr int kAnswerMs = 5000;
    static constexpr const char* kScreenSaverService = "org.freedesktop.ScreenSaver";
    static constexpr const char* kScreenSaverObjectPath = "/org/freedesktop/ScreenSaver";
    static constexpr const char* kScreenSaverInterface = "org.freedesktop.ScreenSaver";

    /// @p idle must outlive this object.
    IdleHolds(IdleController* idle, QDBusConnection bus, Phosphor phosphor = {});
    ~IdleHolds() override;

    /// Starts a hold and gives its ID, or an empty text when the timers of the
    /// shell refuse it. With @p answer, a hold that Phosphor does not confirm
    /// in time ends. Without it, the hold waits for Phosphor.
    /// A hold of the portal stays when Phosphor refuses it.
    QString add(const Request& request, Answer answer = {});
    /// False when there is no such hold.
    bool release(const QString& id);
    [[nodiscard]] QList<Hold> holds() const;
    [[nodiscard]] bool contains(const QString& id) const;

    /// Phosphor came, went, or has a new connection.
    void compositorChanged();

Q_SIGNALS:
    void changed();

private:
    struct Entry
    {
        Hold hold;
        Answer answer;
        int cookie = 0;
        QString phosphorId;
        quint32 screenSaverCookie = 0;
        /// The number of the last request to the compositor. An older answer does not count.
        quint64 request = 0;
        QTimer end;
        QTimer deadline;
    };

    [[nodiscard]] Entry* find(const QString& id) const;
    void askCompositor(Entry& entry);
    void askPhosphor(Entry& entry);
    void askScreenSaver(Entry& entry);
    /// The hold works.
    void confirm(Entry& entry);
    /// Ends the hold with @p error for the one who waits for the answer.
    void refuse(const QString& id, const QString& error);
    bool remove(const QString& id, const QString& error);
    void releaseAtCompositor(Entry& entry);

    IdleController* m_idle;
    QDBusConnection m_bus;
    Phosphor m_phosphor;
    std::vector<std::unique_ptr<Entry>> m_entries;
    quint64 m_lastId = 0;
    quint64 m_lastRequest = 0;
};

/// The idle functions of the Phosphor that @p compositor talks to.
[[nodiscard]] IdleHolds::Phosphor phosphorIdle(PhosphorLiveController& compositor);
/// Tells @p holds when @p compositor connects or goes.
void followCompositor(IdleHolds& holds, const PhosphorLiveController& compositor);
/// Lets @p idle run its times only while no Phosphor runs its own: outside Phosphor, and while @p compositor has the
/// claim on them. So the session always has one program that locks it.
void followCompositor(IdleController& idle, const PhosphorLiveController& compositor);

} // namespace PhosphorShellApp
