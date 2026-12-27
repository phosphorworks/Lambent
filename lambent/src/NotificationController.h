// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "TimedSwitch.h"

#include <QAbstractListModel>
#include <QDateTime>
#include <QFuture>
#include <QHash>
#include <QImage>
#include <QSet>
#include <QVariantMap>
#include <QWindow>
#include <chrono>
#include <functional>
#include <memory>

namespace PhosphorServiceNotifications {
class Notification;
class NotificationModel;
class NotificationServer;
}
namespace PhosphorWayland {
class XdgActivation;
}
namespace PhosphorShellApp {
// Retained, bounded snapshots. Server objects disappear on expiry; history,
// including pictures and read state, remains until explicitly cleared.
class NotificationController : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(bool doNotDisturb READ doNotDisturb WRITE setDoNotDisturb NOTIFY doNotDisturbChanged)
    /// When do not disturb ends by itself, in UTC. Not valid while it is off or has no end.
    Q_PROPERTY(QDateTime doNotDisturbUntil READ doNotDisturbUntil NOTIFY doNotDisturbChanged)
    Q_PROPERTY(bool popupsSuppressed READ popupsSuppressed WRITE setPopupsSuppressed NOTIFY popupsSuppressedChanged)
    Q_PROPERTY(bool serverActive READ isServerActive NOTIFY serverActiveChanged)
    Q_PROPERTY(int count READ rowCount NOTIFY countChanged)
    Q_PROPERTY(int unreadCount READ unreadCount NOTIFY unreadCountChanged)
    Q_PROPERTY(bool canUndo READ canUndo NOTIFY entriesChanged)
public:
    enum Roles {
        IdRole = Qt::UserRole + 1,
        AppNameRole,
        AppIconRole,
        SummaryRole,
        BodyRole,
        TimestampRole,
        UrgencyRole,
        LiveRole,
        UnreadRole,
        PayloadRole
    };
    Q_ENUM(Roles)
    /// Asks the compositor for an activation token for the app that an
    /// action opens: the window that received the click, and the app ID. The
    /// future finishes with the token, or with an empty string.
    using TokenSource = std::function<QFuture<QString>(QWindow* window, const QString& appId)>;
    /// Finds out whether the program with the bus name @p sender belongs to the session itself, and calls @p isSystem
    /// then, at once or later.
    using SystemCheck = std::function<void(const QString& sender, std::function<void()> isSystem)>;
    /// The pause holder of an action that waits for its activation token.
    static constexpr QLatin1StringView kActivationPauseHolder{"activation"};
    /// How long an action waits for its activation token by default. Then it
    /// runs with no token, and an answer that comes later is dropped.
    static constexpr std::chrono::milliseconds kActivationTimeout{1500};

    explicit NotificationController(QObject* parent = nullptr);
    NotificationController(PhosphorServiceNotifications::NotificationServer* server, QObject* parent = nullptr);
    /// For tests: @p tokenSource replaces the compositor's xdg-activation.
    NotificationController(PhosphorServiceNotifications::NotificationServer* server, TokenSource tokenSource,
                           QObject* parent = nullptr);
    ~NotificationController() override;
    /// For tests: how long the actions that start from now on wait for their
    /// activation token.
    void setActivationTimeout(std::chrono::milliseconds timeout);
    /// With @p check, a message of the compositor counts as one of the shell. Without it, only the shell's own do.
    void setSystemCheck(SystemCheck check);
    bool isServerActive() const;
    bool doNotDisturb() const
    {
        return m_quiet.isOn();
    }
    QDateTime doNotDisturbUntil() const
    {
        return m_quiet.until();
    }
    /// The minutes that the user picked, while do not disturb is on. 0 after a restart too.
    int doNotDisturbMinutes() const
    {
        return m_quiet.minutes();
    }
    /// Turns do not disturb off, or on with no end.
    void setDoNotDisturb(bool enabled);
    /// The longest time that setDoNotDisturbFor() accepts.
    static constexpr int kMaxDoNotDisturbMinutes = 24 * 60;
    /// Turns do not disturb on for @p minutes, from 1 to kMaxDoNotDisturbMinutes.
    /// False, with no change, for another number.
    Q_INVOKABLE bool setDoNotDisturbFor(int minutes);
    /// Turns do not disturb on until the next morning (TimedSwitch::tomorrow).
    Q_INVOKABLE void setDoNotDisturbUntilTomorrow();
    /// Saves the state first, and then turns do not disturb off, or on for
    /// @p minutes from 0 to kMaxDoNotDisturbMinutes. 0 is no end. False, with no
    /// change, when the state was not saved or for another number.
    [[nodiscard]] bool saveDoNotDisturb(bool enabled, int minutes);
    /// Compares the end of do not disturb with the clock, after the computer
    /// resumes from sleep.
    void checkDoNotDisturb();
    /// Reads the saved state of do not disturb from @p path, and saves each
    /// change to it. Call it before the event loop runs, so that no popup
    /// shows before the state is known. With no path, nothing is saved.
    void setStateFilePath(const QString& path);
    /// For tests: @p clock replaces the clock of the computer.
    void setClock(TimedSwitch::Clock clock);
    bool popupsSuppressed() const
    {
        return m_popupsSuppressed;
    }
    void setPopupsSuppressed(bool suppressed);
    int unreadCount() const;
    [[nodiscard]] QHash<QString, int> unreadCountsByApp() const;
    bool canUndo() const
    {
        return !m_undo.isEmpty();
    }
    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    PhosphorServiceNotifications::NotificationModel* liveModel() const;
    Q_INVOKABLE uint send(const QString& summary, const QString& body);
    /// Tells the user that the shell did not do what they asked for, and why. It answers the user, so it also shows
    /// during do not disturb. The next refusal takes the place of this one, so there is one message at a time.
    Q_INVOKABLE uint tellRefusal(const QString& title, const QString& reason);
    /// Takes the message with @p id away, when it is still the last refusal and not a message of a program.
    void withdrawRefusal(uint id);
    /// Who wrote a message that sendWithOptions() sends. The popup of a message of
    /// the shell shows more of its text.
    enum class Author {
        Shell,
        Client, ///< A program that sent it through the socket of the shell.
    };
    uint sendWithOptions(const QString& summary, const QString& body, const QString& icon, int urgency = 1,
                         uint replacesId = 0, int expireTimeoutMs = -1, Author author = Author::Shell);
    Q_INVOKABLE void dismiss(uint id);
    Q_INVOKABLE void dismissPopup(uint id);
    Q_INVOKABLE void clear();
    // Clears the cards of one stack: the groupIds of its payload.
    Q_INVOKABLE void clearGroup(const QVariantList& ids);
    Q_INVOKABLE void undoClear();
    Q_INVOKABLE void invokeAction(uint id, const QString& actionKey, const QString& activationToken = QString());
    /// Returns false when nothing starts: the app waits for no answer anymore,
    /// or an action of this notification still waits for its token.
    Q_INVOKABLE bool activate(uint id, const QString& actionKey, QWindow* window);
    /// The same for a command, which has no click. @p tokenSource gets no window.
    bool activateForCommand(uint id, const QString& actionKey, const TokenSource& tokenSource);
    Q_INVOKABLE bool reply(uint id, const QString& text);
    Q_INVOKABLE void setExpiryPaused(uint id, bool paused, const QString& holder);
    Q_INVOKABLE void markRead(uint id);
    Q_INVOKABLE void markAllRead();
    // Stable keys let the view reconcile rows without destroying an expanded
    // message or focused reply when another app sends a notification.
    Q_INVOKABLE QVariantList presentation(bool unreadOnly, bool byApp, const QStringList& expandedGroups) const;
Q_SIGNALS:
    void notificationArrived(const QVariantMap& notification);
    void notificationUpdated(const QVariantMap& notification);
    void notificationRemoved(uint id);
    void dismissAllArrivals();
    void entriesChanged();
    void doNotDisturbChanged();
    /// The user changed do not disturb, but the file at @p path does not have it. So it is lost at a restart.
    void doNotDisturbNotSaved(const QString& path);
    void popupsSuppressedChanged();
    void serverActiveChanged();
    void countChanged();
    void unreadCountChanged();

private:
    struct Entry
    {
        uint id = 0;
        QString appName, appIcon, appKey, desktopEntry, summary, body, replyPlaceholder, replyLabel;
        QDateTime timestamp;
        QVariantList actions;
        QImage image;
        int urgency = 1;
        bool live = true, unread = true, transient = false, skipGrouping = false;
        /// The unique bus name of its program. It is empty for a message that this process sent.
        QString sender;
        /// The shell or the compositor wrote it. No name and no hint of a notification gives this.
        bool fromShell = false;
        /// tellRefusal() sent it.
        bool answersUser = false;
    };
    void attachServer();
    void onNotificationAdded(PhosphorServiceNotifications::Notification* notification);
    void onNotificationClosed(uint id);
    void refreshEntry(PhosphorServiceNotifications::Notification* notification);
    Entry snapshot(PhosphorServiceNotifications::Notification* notification);
    /// Asks for the program of @p sender, when it is not known.
    void checkSender(const QString& sender);
    /// The program of @p sender belongs to the session, so its messages are from the system.
    void onSystemSender(const QString& sender);
    QVariantMap payload(const Entry& entry) const;
    uint notify(const QString& summary, const QString& body, const QString& icon, const QVariantMap& hints,
                uint replacesId, int expireTimeoutMs, Author author);
    QString imageKey(uint id) const;
    int indexOf(uint id) const;
    void changed();
    void removeEntries(const QList<uint>& ids);
    void trim();
    void onQuietChanged();
    /// Turns do not disturb on or off for the user, and tells when it cannot be saved.
    void changeQuiet(bool on, const QDateTime& until = {}, int minutes = 0);
    /// Writes the state to the file. True also when there is no file to write.
    bool saveState(bool on, const QDateTime& until) const;
    void finishActivation(uint id, quint64 generation, const QString& key, const QString& token);
    QList<Entry> m_entries, m_undo;
    QSet<uint> m_images;
    int m_unread = 0;
    /// Do not disturb and its end.
    TimedSwitch m_quiet;
    QString m_statePath;
    /// The state that the last doNotDisturbChanged() gave.
    bool m_wasQuiet = false;
    /// saveDoNotDisturb() has written the state that comes.
    bool m_isQuietSaved = false;
    /// The last change of do not disturb is not in the file.
    bool m_isQuietLost = false;
    bool m_popupsSuppressed = false;
    uint m_refusal = 0; ///< The message of the last tellRefusal().
    bool m_isTellingRefusal = false;
    /// The shell itself sends a message now. The server reports it before Notify() returns.
    bool m_isShellSending = false;
    SystemCheck m_systemCheck;
    /// The bus names of the compositor. The bus never gives a name to a second program.
    QSet<QString> m_systemSenders;
    PhosphorServiceNotifications::NotificationServer* m_server = nullptr;
    std::unique_ptr<PhosphorServiceNotifications::NotificationServer> m_ownedServer;
    std::unique_ptr<PhosphorServiceNotifications::NotificationModel> m_live;
    /// Activation tokens for the apps that actions open. Inert without Wayland.
    /// Null when a test gives a token source.
    std::unique_ptr<PhosphorWayland::XdgActivation> m_activation;
    TokenSource m_tokenSource;
    [[nodiscard]] bool canActivate(uint id) const;
    [[nodiscard]] QString activationAppId(uint id) const;
    void startActivation(uint id, const QString& key, QFuture<QString> request);
    /// An action that waits for its token.
    struct Activation
    {
        /// Tells this request from a later one for the same id, so that the
        /// answer and the timeout of an old request are dropped.
        quint64 generation = 0;
        /// Canceled when the action stops waiting, which ends the request.
        QFuture<QString> request;
    };
    QHash<uint, Activation> m_activating;
    std::chrono::milliseconds m_activationTimeout = kActivationTimeout;
    quint64 m_activationGeneration = 0;
};
}
