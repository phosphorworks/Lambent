// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#include "NotificationController.h"
#include <PhosphorServiceNotifications/Notification.h>
#include <PhosphorServiceNotifications/NotificationModel.h>
#include <PhosphorServiceNotifications/NotificationServer.h>
#include <PhosphorServiceIconTheme/IconImageProvider.h>
#include <PhosphorWayland/XdgActivation.h>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QPointer>
#include <QSaveFile>
#include <QScopedValueRollback>
#include <QTimer>
#include <algorithm>
#include <optional>
#include <utility>

using namespace PhosphorServiceNotifications;
using PhosphorServiceIconTheme::IconImageProvider;
namespace PhosphorShellApp {
namespace {
Q_LOGGING_CATEGORY(lcNotifications, "lambent.notifications", QtWarningMsg)
constexpr int kMaxEntries = 50;
constexpr int kStateVersion = 1;
constexpr QLatin1StringView kVersionKey{"version"};
constexpr QLatin1StringView kEnabledKey{"doNotDisturb"};
constexpr QLatin1StringView kUntilKey{"doNotDisturbUntil"};

struct SavedQuiet
{
    bool on = false;
    /// Not valid when do not disturb has no end.
    QDateTime until;
};

/// The state in @p bytes, or nothing when it is not a state of this version.
std::optional<SavedQuiet> parseState(const QByteArray& bytes)
{
    const QJsonObject state = QJsonDocument::fromJson(bytes).object();
    const QJsonValue on = state.value(kEnabledKey);
    if (state.value(kVersionKey).toInt() != kStateVersion || !on.isBool())
        return std::nullopt;
    SavedQuiet saved{.on = on.toBool(), .until = {}};
    if (const QJsonValue until = state.value(kUntilKey); !until.isUndefined()) {
        saved.until = QDateTime::fromString(until.toString(), Qt::ISODateWithMs);
        // An end with no time zone is not a point in time.
        if (!saved.until.isValid() || saved.until.timeSpec() == Qt::LocalTime)
            return std::nullopt;
    }
    return saved;
}
}
NotificationController::NotificationController(QObject* parent)
    : NotificationController(nullptr, parent)
{
}
NotificationController::NotificationController(NotificationServer* server, QObject* parent)
    : NotificationController(server, TokenSource(), parent)
{
}
NotificationController::NotificationController(NotificationServer* server, TokenSource tokenSource, QObject* parent)
    : QAbstractListModel(parent)
    , m_live(std::make_unique<NotificationModel>())
    , m_tokenSource(std::move(tokenSource))
{
    connect(&m_quiet, &TimedSwitch::changed, this, &NotificationController::onQuietChanged);
    if (!m_tokenSource)
        m_activation = std::make_unique<PhosphorWayland::XdgActivation>();
    if (server)
        m_server = server;
    else {
        m_ownedServer = std::make_unique<NotificationServer>();
        m_server = m_ownedServer.get();
    }
    attachServer();
}
void NotificationController::attachServer()
{
    m_live->setServer(m_server);
    connect(m_server, &NotificationServer::nameAcquiredChanged, this, &NotificationController::serverActiveChanged);
    connect(m_server, &NotificationServer::notificationAdded, this, &NotificationController::onNotificationAdded);
    connect(m_server, &NotificationServer::NotificationClosed, this, [this](uint id, uint) {
        onNotificationClosed(id);
    });
    for (auto* notification : m_server->notifications())
        onNotificationAdded(notification);
}
void NotificationController::setSystemCheck(SystemCheck check)
{
    m_systemCheck = std::move(check);
}
void NotificationController::checkSender(const QString& sender)
{
    if (sender.isEmpty() || !m_systemCheck || m_systemSenders.contains(sender))
        return;
    m_systemCheck(sender, [guard = QPointer(this), sender] {
        if (guard)
            guard->onSystemSender(sender);
    });
}
void NotificationController::onSystemSender(const QString& sender)
{
    m_systemSenders.insert(sender);
    // A slot can change the list, so each entry is looked up again.
    QList<uint> ids;
    for (const Entry& entry : std::as_const(m_entries)) {
        // The newest entry is the first one, and the oldest message shows first.
        if (entry.sender == sender && !entry.fromShell)
            ids.prepend(entry.id);
    }
    for (const uint id : std::as_const(ids)) {
        const int row = indexOf(id);
        if (row < 0 || m_entries[row].sender != sender)
            continue;
        m_entries[row].fromShell = true;
        Q_EMIT dataChanged(index(row), index(row), {PayloadRole});
        // Its popup can be open.
        if (const int now = indexOf(id); now >= 0 && m_entries[now].live)
            Q_EMIT notificationUpdated(payload(m_entries[now]));
    }
}
void NotificationController::setActivationTimeout(std::chrono::milliseconds timeout)
{
    m_activationTimeout = timeout;
}
NotificationController::~NotificationController()
{
    // An open token request can finish while the members go, so no action
    // may wait any more: each pause is released, and an answer that comes
    // later finds no waiting action.
    for (auto it = m_activating.begin(); it != m_activating.end(); ++it) {
        it->request.cancel();
        m_server->setExpiryPaused(it.key(), false, kActivationPauseHolder);
    }
    m_activating.clear();
    for (uint id : m_images)
        IconImageProvider::clearImage(imageKey(id));
}
bool NotificationController::isServerActive() const
{
    return m_server->nameAcquired();
}
int NotificationController::unreadCount() const
{
    return m_unread;
}
QHash<QString, int> NotificationController::unreadCountsByApp() const
{
    QHash<QString, int> counts;
    for (const Entry& e : m_entries) {
        if (!e.unread) {
            continue;
        }
        const QString key = e.appKey.trimmed().toLower();
        const QString name = e.appName.trimmed().toLower();
        if (!key.isEmpty()) {
            counts[key] += 1;
        }
        if (!name.isEmpty() && name != key) {
            counts[name] += 1;
        }
    }
    return counts;
}
NotificationModel* NotificationController::liveModel() const
{
    return m_live.get();
}
int NotificationController::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : m_entries.size();
}
QVariant NotificationController::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_entries.size())
        return {};
    const auto& e = m_entries.at(index.row());
    switch (role) {
    case IdRole:
        return e.id;
    case AppNameRole:
        return e.appName;
    case AppIconRole:
        return e.appIcon;
    case SummaryRole:
        return e.summary;
    case BodyRole:
        return e.body;
    case TimestampRole:
        return e.timestamp;
    case UrgencyRole:
        return e.urgency;
    case LiveRole:
        return e.live;
    case UnreadRole:
        return e.unread;
    case PayloadRole:
        return payload(e);
    default:
        return {};
    }
}
QHash<int, QByteArray> NotificationController::roleNames() const
{
    return {{IdRole, "notificationId"}, {AppNameRole, "appName"}, {AppIconRole, "appIcon"},
            {SummaryRole, "summary"},   {BodyRole, "body"},       {TimestampRole, "timestamp"},
            {UrgencyRole, "urgency"},   {LiveRole, "live"},       {UnreadRole, "unread"},
            {PayloadRole, "payload"}};
}
QString NotificationController::imageKey(uint id) const
{
    return QStringLiteral("notification-%1-%2").arg(quintptr(this), 0, 16).arg(id);
}
NotificationController::Entry NotificationController::snapshot(Notification* n)
{
    Entry e;
    e.id = n->id();
    e.appName = n->appName().isEmpty() ? tr("Notification") : n->appName();
    e.appIcon = n->appIcon().isEmpty() ? n->desktopEntry() : n->appIcon();
    e.desktopEntry = n->desktopEntry();
    e.appKey = n->desktopEntry().isEmpty() ? e.appName : n->desktopEntry();
    e.sender = n->sender();
    e.fromShell = m_isShellSending || m_systemSenders.contains(e.sender);
    e.answersUser = m_isTellingRefusal;
    e.summary = n->summary();
    e.body = n->body();
    e.timestamp = n->timestamp();
    e.urgency = n->urgency();
    e.transient = n->transient();
    e.skipGrouping = n->hints().value(QStringLiteral("x-kde-skipGrouping")).toBool();
    e.replyPlaceholder = n->hints().value(QStringLiteral("x-kde-reply-placeholder-text")).toString();
    e.replyLabel = n->hints().value(QStringLiteral("x-kde-reply-submit-button-text")).toString();
    const auto actions = n->actions();
    for (int i = 0; i + 1 < actions.size(); i += 2)
        e.actions.append(QVariantMap{{QStringLiteral("key"), actions[i]}, {QStringLiteral("label"), actions[i + 1]}});
    e.image = n->image();
    if (e.image.width() > 1024 || e.image.height() > 1024)
        e.image = e.image.scaled(1024, 1024, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    if (!e.image.isNull()) {
        IconImageProvider::setImage(imageKey(e.id), e.image);
        m_images.insert(e.id);
    } else {
        IconImageProvider::clearImage(imageKey(e.id));
        m_images.remove(e.id);
    }
    return e;
}
QVariantMap NotificationController::payload(const Entry& e) const
{
    // The image registry outlives the server object. Revisioned URLs invalidate
    // Qt's image cache on replaces_id without changing the card's identity.
    const QString image = e.image.isNull()
        ? QString()
        : QStringLiteral("image://phosphor-service-icontheme/%1?v=%2").arg(imageKey(e.id)).arg(e.image.cacheKey());
    return {{QStringLiteral("id"), e.id},
            {QStringLiteral("appName"), e.appName},
            {QStringLiteral("appIcon"), e.appIcon},
            {QStringLiteral("appKey"), e.appKey},
            {QStringLiteral("desktopEntry"), e.desktopEntry},
            {QStringLiteral("summary"), e.summary},
            {QStringLiteral("body"), e.body},
            {QStringLiteral("timestamp"), e.timestamp},
            {QStringLiteral("urgency"), e.urgency},
            {QStringLiteral("live"), e.live},
            {QStringLiteral("unread"), e.unread},
            {QStringLiteral("transient"), e.transient},
            {QStringLiteral("fromShell"), e.fromShell},
            {QStringLiteral("answersUser"), e.answersUser},
            {QStringLiteral("imageSource"), image},
            {QStringLiteral("imageWidth"), e.image.width()},
            {QStringLiteral("imageHeight"), e.image.height()},
            {QStringLiteral("actions"), e.live ? e.actions : QVariantList{}},
            {QStringLiteral("replyPlaceholder"), e.replyPlaceholder},
            {QStringLiteral("replyLabel"), e.replyLabel},
            {QStringLiteral("managed"), true},
            {QStringLiteral("timeout"), 0}};
}
void NotificationController::setDoNotDisturb(bool enabled)
{
    changeQuiet(enabled);
}
void NotificationController::changeQuiet(bool on, const QDateTime& until, int minutes)
{
    m_isQuietLost = false;
    if (on)
        m_quiet.turnOn(until, minutes);
    else
        m_quiet.turnOff();
    if (std::exchange(m_isQuietLost, false))
        Q_EMIT doNotDisturbNotSaved(m_statePath);
}
bool NotificationController::setDoNotDisturbFor(int minutes)
{
    if (minutes < 1 || minutes > kMaxDoNotDisturbMinutes)
        return false;
    changeQuiet(true, m_quiet.now().addSecs(qint64(minutes) * 60), minutes);
    return true;
}
void NotificationController::setDoNotDisturbUntilTomorrow()
{
    changeQuiet(true, TimedSwitch::tomorrow(m_quiet.now()));
}
bool NotificationController::saveDoNotDisturb(bool enabled, int minutes)
{
    if (minutes < 0 || minutes > kMaxDoNotDisturbMinutes)
        return false;
    const QDateTime until = enabled && minutes > 0 ? m_quiet.now().addSecs(qint64(minutes) * 60).toUTC() : QDateTime();
    if (!saveState(enabled, until))
        return false;
    const QScopedValueRollback guard(m_isQuietSaved, true);
    if (enabled)
        m_quiet.turnOn(until, minutes);
    else
        m_quiet.turnOff();
    return true;
}
void NotificationController::checkDoNotDisturb()
{
    m_quiet.check();
}
void NotificationController::setClock(TimedSwitch::Clock clock)
{
    m_quiet.setClock(std::move(clock));
}
void NotificationController::onQuietChanged()
{
    if (!m_isQuietSaved)
        m_isQuietLost = !saveState(m_quiet.isOn(), m_quiet.until());
    const bool quiet = m_quiet.isOn();
    const bool wasQuiet = std::exchange(m_wasQuiet, quiet);
    if (quiet && !wasQuiet)
        Q_EMIT dismissAllArrivals();
    Q_EMIT doNotDisturbChanged();
}
void NotificationController::setStateFilePath(const QString& path)
{
    // No save while the state is read.
    m_statePath.clear();
    SavedQuiet saved;
    if (QFile file(path); file.exists()) {
        if (!file.open(QIODevice::ReadOnly)) {
            qCWarning(lcNotifications) << "Could not open the state of do not disturb:" << path << file.errorString();
        } else if (const auto parsed = parseState(file.readAll())) {
            saved = *parsed;
        } else {
            qCWarning(lcNotifications) << "Ignoring the state of do not disturb, which is not valid:" << path;
        }
    }
    if (saved.on)
        m_quiet.turnOn(saved.until);
    else
        m_quiet.turnOff();
    m_statePath = path;
    // The end passed while the shell did not run.
    if (saved.on && !m_quiet.isOn())
        saveState(false, {});
}
bool NotificationController::saveState(bool on, const QDateTime& until) const
{
    if (m_statePath.isEmpty())
        return true;
    QJsonObject state{{kVersionKey, kStateVersion}, {kEnabledKey, on}};
    if (until.isValid())
        state.insert(kUntilKey, until.toString(Qt::ISODateWithMs));
    const QByteArray bytes = QJsonDocument(state).toJson();
    QSaveFile file(m_statePath);
    if (!QDir().mkpath(QFileInfo(m_statePath).absolutePath()) || !file.open(QIODevice::WriteOnly)
        || file.write(bytes) != bytes.size() || !file.commit()) {
        qCWarning(lcNotifications) << "Could not save the state of do not disturb:" << m_statePath
                                   << file.errorString();
        return false;
    }
    return true;
}
void NotificationController::setPopupsSuppressed(bool suppressed)
{
    if (m_popupsSuppressed == suppressed)
        return;
    m_popupsSuppressed = suppressed;
    if (suppressed)
        Q_EMIT dismissAllArrivals();
    Q_EMIT popupsSuppressedChanged();
}
uint NotificationController::send(const QString& summary, const QString& body)
{
    return notify(summary, body, QStringLiteral("notifications"), {}, 0, -1, Author::Shell);
}
uint NotificationController::tellRefusal(const QString& title, const QString& reason)
{
    // A new message and no update: an update shows no popup when the one from before is gone or covered.
    withdrawRefusal(m_refusal);
    const QScopedValueRollback telling(m_isTellingRefusal, true);
    m_refusal = send(title, reason);
    return m_refusal;
}
void NotificationController::withdrawRefusal(uint id)
{
    if (id == 0 || id != m_refusal)
        return;
    m_refusal = 0;
    bool isRemoved = m_undo.removeIf([id](const Entry& entry) {
        return entry.id == id;
    }) > 0;
    if (const int row = indexOf(id); row >= 0) {
        beginRemoveRows({}, row, row);
        m_entries.removeAt(row);
        endRemoveRows();
        isRemoved = true;
    }
    m_server->dismissNotification(id);
    if (isRemoved)
        changed();
}
uint NotificationController::sendWithOptions(const QString& summary, const QString& body, const QString& icon,
                                             int urgency, uint replacesId, int expireTimeoutMs, Author author)
{
    const uint clampedUrgency = static_cast<uint>(std::clamp(urgency, 0, 2));
    const QVariantMap hints{{QStringLiteral("urgency"), clampedUrgency}};
    const QString effectiveIcon = icon.isEmpty() ? QStringLiteral("notifications") : icon;
    return notify(summary, body, effectiveIcon, hints, replacesId, expireTimeoutMs, author);
}
uint NotificationController::notify(const QString& summary, const QString& body, const QString& icon,
                                    const QVariantMap& hints, uint replacesId, int expireTimeoutMs, Author author)
{
    const QScopedValueRollback sending(m_isShellSending, author == Author::Shell);
    return m_server->Notify(QStringLiteral("Phosphor"), replacesId, icon, summary, body, {}, hints, expireTimeoutMs);
}
void NotificationController::onNotificationAdded(Notification* notification)
{
    if (!notification)
        return;
    connect(notification, &Notification::changed, this, [this, notification] {
        refreshEntry(notification);
    });
    const Entry entry = snapshot(notification);
    beginInsertRows({}, 0, 0);
    m_entries.prepend(entry);
    endInsertRows();
    trim();
    changed();
    // Do not disturb does not stop a critical one or an answer to the user. The host shows no popup while
    // they are suppressed, and keeps a critical one for the end of the lock screen.
    if (entry.urgency == 2 || ((entry.answersUser || !m_quiet.isOn()) && !m_popupsSuppressed))
        Q_EMIT notificationArrived(payload(entry));
    checkSender(entry.sender);
}
void NotificationController::refreshEntry(Notification* notification)
{
    const int row = indexOf(notification->id());
    if (row < 0)
        return;
    // tellRefusal() never updates its message, so a program wrote this one.
    if (notification->id() == m_refusal)
        m_refusal = 0;
    const int urgency = m_entries[row].urgency;
    const QString senderBefore = m_entries[row].sender;
    bool unread = m_entries[row].unread;
    m_entries[row] = snapshot(notification);
    // It became critical, so it is new for the user, also after the list showed it.
    unread = unread || (urgency < 2 && m_entries[row].urgency == 2);
    m_entries[row].unread = unread;
    Q_EMIT dataChanged(index(row), index(row));
    const QString sender = m_entries[row].sender;
    Q_EMIT notificationUpdated(payload(m_entries[row]));
    changed();
    // A progress message changes often, and its program is the same.
    if (sender != senderBefore)
        checkSender(sender);
}
void NotificationController::onNotificationClosed(uint id)
{
    Q_EMIT notificationRemoved(id);
    const int row = indexOf(id);
    if (row < 0)
        return;
    if (m_entries[row].transient) {
        beginRemoveRows({}, row, row);
        m_entries.removeAt(row);
        endRemoveRows();
    } else {
        m_entries[row].live = false;
        Q_EMIT dataChanged(index(row), index(row), {LiveRole, PayloadRole});
    }
    changed();
}
void NotificationController::dismissPopup(uint id)
{
    m_server->dismissNotification(id);
}
void NotificationController::dismiss(uint id)
{
    if (indexOf(id) >= 0)
        removeEntries({id});
}
void NotificationController::clear()
{
    QList<uint> ids;
    for (const auto& e : m_entries)
        ids.append(e.id);
    if (!ids.isEmpty())
        removeEntries(ids);
}
void NotificationController::clearGroup(const QVariantList& ids)
{
    QList<uint> known;
    for (const QVariant& value : ids) {
        const uint id = value.toUInt();
        if (indexOf(id) >= 0) {
            known.append(id);
        }
    }
    if (!known.isEmpty()) {
        removeEntries(known);
    }
}
void NotificationController::removeEntries(const QList<uint>& ids)
{
    m_undo.clear();
    for (uint id : ids) {
        int row = indexOf(id);
        if (row < 0)
            continue;
        Entry entry = m_entries[row];
        entry.live = false;
        if (!entry.transient)
            m_undo.append(entry);
        beginRemoveRows({}, row, row);
        m_entries.removeAt(row);
        endRemoveRows();
        m_server->dismissNotification(id);
    }
    changed();
}
void NotificationController::undoClear()
{
    if (m_undo.isEmpty())
        return;
    beginResetModel();
    for (const auto& entry : m_undo)
        if (indexOf(entry.id) < 0)
            m_entries.append(entry);
    m_undo.clear();
    std::stable_sort(m_entries.begin(), m_entries.end(), [](const Entry& a, const Entry& b) {
        return a.id > b.id;
    });
    while (m_entries.size() > kMaxEntries)
        m_entries.removeLast();
    endResetModel();
    changed();
}
void NotificationController::invokeAction(uint id, const QString& key, const QString& token)
{
    if (indexOf(id) < 0)
        return;
    markRead(id);
    m_server->invokeAction(id, key, token);
}
bool NotificationController::canActivate(uint id) const
{
    const int row = indexOf(id);
    return row >= 0 && m_entries[row].live && !m_activating.contains(id);
}
// The desktop entry, which the server keeps only when it is a desktop file ID. An empty one is not sent.
QString NotificationController::activationAppId(uint id) const
{
    return m_entries[indexOf(id)].desktopEntry;
}
bool NotificationController::activate(uint id, const QString& key, QWindow* window)
{
    if (!canActivate(id))
        return false;
    // The token lets the app that the action opens take focus. The click on
    // the notification is the last input event, so the request names it.
    if (m_tokenSource)
        startActivation(id, key, m_tokenSource(window, activationAppId(id)));
    else if (m_activation->isSupported())
        startActivation(id, key, m_activation->requestToken(window, activationAppId(id)));
    else
        invokeAction(id, key);
    return true;
}
bool NotificationController::activateForCommand(uint id, const QString& key, const TokenSource& tokenSource)
{
    if (!canActivate(id))
        return false;
    startActivation(id, key, tokenSource(nullptr, activationAppId(id)));
    return true;
}
void NotificationController::startActivation(uint id, const QString& key, QFuture<QString> request)
{
    const quint64 generation = ++m_activationGeneration;
    m_activating.insert(id, Activation{generation, request});
    // The notification must not expire while the compositor answers.
    setExpiryPaused(id, true, kActivationPauseHolder);
    // The answer can come inside the dispatch of a Wayland event. The action
    // runs from the event loop instead, and not at all once this is gone.
    request.then(this, [this, id, generation, key](const QString& token) {
        QMetaObject::invokeMethod(
            this,
            [this, id, generation, key, token] {
                finishActivation(id, generation, key, token);
            },
            Qt::QueuedConnection);
    });
    QTimer::singleShot(m_activationTimeout, this, [this, id, generation, key] {
        // The request ends: a late answer goes nowhere.
        if (const auto it = m_activating.find(id); it != m_activating.end() && it->generation == generation)
            it->request.cancel();
        finishActivation(id, generation, key, QString());
    });
}
void NotificationController::finishActivation(uint id, quint64 generation, const QString& key, const QString& token)
{
    const auto it = m_activating.constFind(id);
    if (it == m_activating.cend() || it->generation != generation)
        return;
    m_activating.erase(it);
    setExpiryPaused(id, false, kActivationPauseHolder);
    // The notification can have closed while the compositor answered. Its
    // action then runs nowhere, so the entry stays as it is.
    const int row = indexOf(id);
    if (row < 0 || !m_entries[row].live)
        return;
    invokeAction(id, key, token);
}
bool NotificationController::reply(uint id, const QString& text)
{
    if (!m_server->reply(id, text))
        return false;
    markRead(id);
    return true;
}
void NotificationController::setExpiryPaused(uint id, bool paused, const QString& holder)
{
    m_server->setExpiryPaused(id, paused, holder);
}
void NotificationController::markRead(uint id)
{
    const int row = indexOf(id);
    if (row < 0 || !m_entries[row].unread)
        return;
    m_entries[row].unread = false;
    Q_EMIT dataChanged(index(row), index(row), {UnreadRole, PayloadRole});
    Q_EMIT notificationUpdated(payload(m_entries[row]));
    changed();
}
void NotificationController::markAllRead()
{
    if (!m_unread)
        return;
    for (auto& entry : m_entries)
        entry.unread = false;
    Q_EMIT dataChanged(index(0), index(m_entries.size() - 1), {UnreadRole, PayloadRole});
    changed();
}
int NotificationController::indexOf(uint id) const
{
    for (int i = 0; i < m_entries.size(); ++i)
        if (m_entries[i].id == id)
            return i;
    return -1;
}
void NotificationController::trim()
{
    while (m_entries.size() > kMaxEntries) {
        const auto entry = m_entries.last();
        const int row = m_entries.size() - 1;
        beginRemoveRows({}, row, row);
        m_entries.removeLast();
        endRemoveRows();
        m_server->dismissNotification(entry.id);
    }
}
void NotificationController::changed()
{
    const int unread = std::count_if(m_entries.cbegin(), m_entries.cend(), [](const Entry& e) {
        return e.unread;
    });
    if (m_unread != unread) {
        m_unread = unread;
        Q_EMIT unreadCountChanged();
    }
    QSet<uint> retained;
    for (const auto& entry : m_entries)
        retained.insert(entry.id);
    for (const auto& entry : m_undo)
        retained.insert(entry.id);
    for (uint id : m_images - retained) {
        IconImageProvider::clearImage(imageKey(id));
        m_images.remove(id);
    }
    Q_EMIT countChanged();
    Q_EMIT entriesChanged();
}
QVariantList NotificationController::presentation(bool unreadOnly, bool byApp, const QStringList& expanded) const
{
    QVariantList rows;
    auto append = [&rows](uint id, const QVariantMap& value) {
        rows.append(QVariantMap{{QStringLiteral("kind"), QStringLiteral("notification")},
                                {QStringLiteral("key"), QStringLiteral("n%1").arg(id)},
                                {QStringLiteral("payload"), value}});
    };
    // The newest entry is the first one.
    QList<const Entry*> entries;
    for (const auto& e : m_entries) {
        if (!unreadOnly || e.unread)
            entries.append(&e);
    }
    // A stack never hides a critical notification.
    auto alone = [byApp](const Entry* e) {
        return !byApp || e->skipGrouping || e->urgency == 2;
    };
    auto card = [&](const Entry* e) {
        append(e->id, payload(*e));
    };
    QSet<QString> visited;
    for (const auto* entry : entries) {
        if (alone(entry)) {
            card(entry);
            continue;
        }
        const QString groupKey = entry->appKey;
        if (visited.contains(groupKey))
            continue;
        visited.insert(groupKey);
        QList<const Entry*> group;
        for (const auto* other : entries)
            if (!alone(other) && other->appKey == entry->appKey)
                group.append(other);
        // The newest card is the top of the stack and knows the others.
        auto top = payload(*entry);
        if (group.size() > 1) {
            QVariantList ids;
            for (const auto* other : group) {
                ids.append(other->id);
            }
            top.insert(QStringLiteral("groupKey"), groupKey);
            top.insert(QStringLiteral("groupIds"), ids);
        }
        append(entry->id, top);
        if (expanded.contains(groupKey))
            for (int i = 1; i < group.size(); ++i)
                card(group[i]);
    }
    return rows;
}
}
