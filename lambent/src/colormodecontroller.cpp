// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#include "ColorModeController.h"
#include "PhosphorShellI18n.h"
#include <PhosphorTheme/AppearanceStore.h>
#include <QDBusError>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QDBusVariant>
#include <QScopedValueRollback>
#include <utility>

namespace PhosphorShellApp {
namespace {
const QString PortalPath = QStringLiteral("/org/freedesktop/portal/desktop");
const QString SettingsInterface = QStringLiteral("org.freedesktop.portal.Settings");
const QString AppearanceGroup = QStringLiteral("org.freedesktop.appearance");
const QString ColorSchemeKey = QStringLiteral("color-scheme");
const QString NotFoundError = QStringLiteral("org.freedesktop.portal.Error.NotFound");
}
ColorModeController::ColorModeController(PhosphorTheme::AppearanceStore* store, QObject* parent)
    : ColorModeController(store, QDBusConnection::sessionBus(), QStringLiteral("org.freedesktop.portal.Desktop"),
                          parent)
{
}
ColorModeController::ColorModeController(PhosphorTheme::AppearanceStore* store, const QDBusConnection& bus,
                                         const QString& service, QObject* parent)
    : QObject(parent)
    , m_store(store)
    , m_bus(bus)
    , m_service(service)
{
    m_followsSystem = followsSystem();
    m_wasEditing = store && store->editing();
    m_wasDirty = store && store->dirty();
    if (store)
        m_lastValues = store->values();
    connect(store, &PhosphorTheme::AppearanceStore::changed, this, [this] {
        // While the shell has a mode of its own, its settings portal serves
        // color-scheme, and a value that the frontend gives then can be the
        // shell's own. On the change to "follow system" the portal stops, so
        // read again: the answer is now the system's. The choice takes that
        // value when it comes (endSystemChoice).
        const bool follows = followsSystem();
        const bool editing = m_store->editing();
        const bool dirty = m_store->dirty();
        const QVariantMap values = m_store->values();
        if (follows && !m_followsSystem) {
            if (!m_systemChoicePending) {
                m_systemChoicePending = true;
                m_darkBeforeSystemChoice = effectiveDark();
            }
            m_choiceUnfinished = false;
            // Measured after the write. The end of a preview (Discard) or a
            // Revert brings a saved "follow system" back: that is no choice
            // of the user, and its answer changes nothing that is saved.
            m_choiceRestoresSaved = (m_wasEditing && !editing) || (editing && !m_store->dirty());
            m_choiceStartedDirty = editing && m_store->dirty();
            m_followsSystem = follows;
            refresh();
        } else if (!follows) {
            m_systemChoicePending = false;
            m_choiceUnfinished = false;
        } else if ((m_systemChoicePending || m_choiceUnfinished) && m_wasEditing && m_wasDirty && (!editing || !dirty)
                   && values != m_lastValues) {
            // A Revert or a Discard while the choice waits: the draft went
            // back to what is saved, which follows the system. The answer of
            // the choice then changes nothing that is saved. (An Apply saves
            // the draft as it is, and the values do not change.)
            m_choiceRestoresSaved = true;
            m_choiceStartedDirty = false;
        }
        m_followsSystem = follows;
        m_wasEditing = editing;
        m_wasDirty = dirty;
        m_lastValues = values;
        syncAppearance();
        notifyChanged();
    });
    connect(store, &PhosphorTheme::AppearanceStore::errorChanged, this, &ColorModeController::notifyChanged);
    m_bus.connect(m_service, PortalPath, SettingsInterface, QStringLiteral("SettingChanged"), this,
                  SLOT(settingChanged(QString, QString, QDBusVariant)));
    auto* watcher = new QDBusServiceWatcher(m_service, m_bus, QDBusServiceWatcher::WatchForOwnerChange, this);
    connect(watcher, &QDBusServiceWatcher::serviceOwnerChanged, this,
            [this](const QString&, const QString&, const QString& owner) {
                ++m_generation;
                if (owner.isEmpty()) {
                    // No frontend: a choice that waits gets no answer now. It
                    // keeps what it saved, and the next read ends it.
                    endSystemChoice(SystemMode::Unknown);
                    setUnavailable(PhosphorI18n::tr(
                        "The system color preference is unavailable. Your current appearance is kept."));
                } else {
                    refresh();
                }
            });
    notifyChanged();
    refresh();
}
void ColorModeController::notifyChanged()
{
    const QVariantList next{mode(),          m_reachable,     systemKnown(), m_systemDark,
                            effectiveDark(), previewActive(), error()};
    if (next == m_snapshot)
        return;
    m_snapshot = next;
    Q_EMIT changed();
}
bool ColorModeController::followsSystem() const
{
    return m_store && m_store->values().value(QStringLiteral("followSystemColorScheme")).toBool();
}
bool ColorModeController::isFileFaulty() const
{
    return m_store && m_store->unreadable();
}

QString ColorModeController::mode() const
{
    if (followsSystem())
        return QStringLiteral("system");
    return effectiveDark() ? QStringLiteral("dark") : QStringLiteral("light");
}
bool ColorModeController::effectiveDark() const
{
    return !m_store || m_store->values().value(QStringLiteral("colorMode")).toString() != QLatin1String("light");
}
bool ColorModeController::previewActive() const
{
    return m_store && m_store->editing();
}
bool ColorModeController::systemKnown() const
{
    return m_reachable && m_systemKnown && !m_systemChoicePending && followsSystem();
}
QString ColorModeController::error() const
{
    if (m_store && !m_store->error().isEmpty())
        return m_store->error();
    if (!m_frontendError.isEmpty())
        return m_frontendError;
    if (m_noSystemBackend)
        return PhosphorI18n::tr("The system has no color preference to follow. Your mode is kept.");
    return {};
}
bool ColorModeController::setMode(const QString& mode)
{
    if (!m_store || (mode == QLatin1String("system") && !m_reachable))
        return false;
    if (mode == QLatin1String("system") && followsSystem()) {
        // Chosen again: the shell follows already, also while the choice
        // waits for the mode of the system. Nothing to write.
        return true;
    }
    if (mode == QLatin1String("system")) {
        // The value that the controller holds can be the shell's own, so the
        // mode of the system is not known yet: keep the look until the read
        // that the change starts has its answer.
        m_systemChoicePending = true;
        m_darkBeforeSystemChoice = effectiveDark();
        if (m_store->setColorMode(mode, m_darkBeforeSystemChoice))
            return true;
        m_systemChoicePending = false;
        return false;
    }
    if (!m_store->setColorMode(mode, m_systemDark))
        return false;
    // A mode of its own: the reason that no backend has a mode to follow is
    // about the last choice of "follow system", and goes.
    if (std::exchange(m_noSystemBackend, false))
        notifyChanged();
    return true;
}
void ColorModeController::syncAppearance()
{
    // A choice of "follow system" that waits for its value has no value of
    // the system yet: nothing to give the store.
    if (!m_store || !m_reachable || !m_systemKnown || m_syncing || m_systemChoicePending)
        return;
    QScopedValueRollback guard(m_syncing, true);
    m_store->updateSystemColorScheme(m_systemDark);
}
void ColorModeController::setChoiceEnd(const QString& mode, bool dark)
{
    QScopedValueRollback guard(m_syncing, true);
    // The choice made the draft differ from what is saved, and now it does
    // not: the user applied it, and Appearance is still open. Its end is
    // saved too.
    const bool applied = m_store->editing() && m_choiceStartedDirty && !m_store->dirty();
    if (m_store->setColorMode(mode, dark) && applied)
        m_store->saveProgramChange();
}
void ColorModeController::endSystemChoice(SystemMode mode)
{
    const bool pending = std::exchange(m_systemChoicePending, false);
    const bool unfinished = std::exchange(m_choiceUnfinished, false);
    if ((!pending && !unfinished) || !m_store)
        return;
    if (mode == SystemMode::Unknown) {
        // The frontend failed for now (no reply, no owner). The saved choice
        // stays, with the look from before it. The next answer of the system
        // finishes it with the same context: a read or a signal.
        m_choiceUnfinished = true;
        return;
    }
    if (mode == SystemMode::None) {
        // No settings backend has the key: there is no system mode to follow.
        // A saved "follow system" that a preview brought back stays, and the
        // reason shows. After a choice, the mode from before it comes back,
        // and with it the color-scheme that the shell serves.
        if (m_choiceRestoresSaved)
            return;
        setChoiceEnd(m_darkBeforeSystemChoice ? QStringLiteral("dark") : QStringLiteral("light"),
                     m_darkBeforeSystemChoice);
        return;
    }
    if (m_store->editing() && m_choiceStartedDirty) {
        // A choice in a preview: the mode of the system is a step of the
        // draft, so the user sees it before Apply.
        setChoiceEnd(QStringLiteral("system"), m_systemDark);
        return;
    }
    // A choice that is saved follows the system as every later change does.
    syncAppearance();
}
void ColorModeController::setUnavailable(const QString& error)
{
    m_reachable = false;
    m_systemKnown = false;
    m_frontendError = error;
    notifyChanged();
}
void ColorModeController::readFailed(const QString& errorName, bool choosing)
{
    if (errorName != NotFoundError) {
        endSystemChoice(SystemMode::Unknown);
        setUnavailable(
            PhosphorI18n::tr("The system color preference is unavailable. Your current appearance is kept."));
        return;
    }
    // The frontend answers, and no settings backend has the key. That is a
    // reason to show only when the shell asked for the mode of the system:
    // a read while it has a mode of its own can come before its own portal
    // is on the bus, or after.
    m_reachable = true;
    m_frontendError.clear();
    if (choosing) {
        m_noSystemBackend = true;
        m_systemKnown = false;
    }
    endSystemChoice(SystemMode::None);
    notifyChanged();
}
void ColorModeController::refresh()
{
    const auto generation = ++m_generation;
    const bool choosing = m_systemChoicePending || followsSystem();
    // Prefer Settings v2 ReadOne (single-wrapped variant), falling back to
    // deprecated v1 Read only when the portal rejects ReadOne with UnknownMethod.
    sendReadCall(QStringLiteral("ReadOne"), generation, choosing);
}
void ColorModeController::sendReadCall(const QString& method, quint64 generation, bool choosing)
{
    auto call = QDBusMessage::createMethodCall(m_service, PortalPath, SettingsInterface, method);
    call << AppearanceGroup << ColorSchemeKey;
    auto* watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(call, 5000), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, method, generation, choosing](QDBusPendingCallWatcher* call) {
                call->deleteLater();
                if (generation != m_generation)
                    return;
                const QDBusPendingReply<QDBusVariant> reply = *call;
                if (reply.isError()) {
                    if (method == QLatin1String("ReadOne") && reply.error().type() == QDBusError::UnknownMethod) {
                        sendReadCall(QStringLiteral("Read"), generation, choosing);
                        return;
                    }
                    readFailed(reply.error().name(), choosing);
                    return;
                }
                acceptScheme(reply.value().variant(), true);
            });
}
void ColorModeController::acceptScheme(const QVariant& value, bool fromRead)
{
    auto scheme = value;
    for (int i = 0; i < 3 && scheme.metaType() == QMetaType::fromType<QDBusVariant>(); ++i)
        scheme = scheme.value<QDBusVariant>().variant();
    if (scheme.metaType().id() != QMetaType::UInt) {
        if (fromRead || (m_choiceUnfinished && followsSystem()))
            endSystemChoice(SystemMode::None);
        setUnavailable(PhosphorI18n::tr("The system returned an invalid color preference."));
        return;
    }
    // The frontend answers.
    m_reachable = true;
    m_frontendError.clear();
    // While the shell has a mode of its own, the value can be the shell's
    // own color-scheme, which its settings portal serves then: it says
    // nothing of the system. So does a signal while a choice of "follow
    // system" waits: it can be an own value that was on its way. Only the
    // read that the choice started ends it.
    if (followsSystem() && (fromRead || !m_systemChoicePending)) {
        m_systemKnown = true;
        m_systemDark = scheme.toUInt() == 1;
        m_noSystemBackend = false;
        if (fromRead || m_choiceUnfinished)
            endSystemChoice(SystemMode::Found);
        syncAppearance();
    }
    notifyChanged();
}
void ColorModeController::settingChanged(const QString& group, const QString& key, const QDBusVariant& value)
{
    if (group != AppearanceGroup || key != ColorSchemeKey)
        return;
    // A live signal supersedes any older in-flight snapshot, but not the
    // read that a choice of "follow system" waits for.
    if (!m_systemChoicePending)
        ++m_generation;
    acceptScheme(value.variant(), false);
}
}
