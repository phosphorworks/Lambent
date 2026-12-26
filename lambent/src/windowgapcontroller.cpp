// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#include "WindowGapController.h"

#include "PlacementSettings.h"

#include <PhosphorIpc/IpcClient.h>
#include <PhosphorTheme/AppearanceStore.h>

#include <QJsonObject>
#include <QLoggingCategory>
#include <QScopedValueRollback>

#include <chrono>
#include <utility>

Q_LOGGING_CATEGORY(lcWindowGap, "lambent.windowgap", QtWarningMsg)

namespace PhosphorShellApp {
namespace {
const QString GapSetting = QStringLiteral("gap");
const QString CompositorGap = QStringLiteral("innerGap");
constexpr std::chrono::seconds BusyRetryInterval{1};
}
WindowGapController::WindowGapController(PhosphorTheme::AppearanceStore* store, PlacementSettings* settings,
                                         QObject* parent)
    : QObject(parent)
    , m_store(store)
    , m_settings(settings)
    , m_gap(storeGap())
    , m_savedGap(m_gap)
    , m_editing(store && store->editing())
    , m_unreadable(store && store->unreadable())
    , m_neverRead(store && store->neverRead())
{
    if (!store || !settings)
        return;
    connect(store, &PhosphorTheme::AppearanceStore::changed, this, &WindowGapController::storeChanged);
    // The store tells its new values first and clears its error after that.
    // So a change that comes later is one of the user. A file that is gone, or
    // that has the values of the store, gives only this signal. The compositor can have a new value of another program
    // from the time when the store could not save it.
    connect(store, &PhosphorTheme::AppearanceStore::errorChanged, this, [this] {
        const bool recovered = m_unreadable && !m_store->unreadable();
        m_unreadable = m_store->unreadable();
        m_neverRead = m_store->neverRead();
        if (recovered)
            adopt();
    });
    connect(settings, &PlacementSettings::ready, this, &WindowGapController::hostReady);
    connect(settings, &PlacementSettings::lost, this, &WindowGapController::hostLost);
    const auto retryBusyDraft = [this] {
        if (std::exchange(m_isBusy, false))
            sync();
    };
    m_busyRetry.setSingleShot(true);
    m_busyRetry.setInterval(BusyRetryInterval);
    connect(&m_busyRetry, &QTimer::timeout, this, retryBusyDraft);
    connect(settings, &PlacementSettings::changed, this, [this, retryBusyDraft](const QStringList& keys) {
        // The other preview can be over.
        retryBusyDraft();
        if (keys.contains(CompositorGap))
            read();
    });
    connect(settings, &PlacementSettings::unlocked, this, [this] {
        sync();
        read();
    });
}
int WindowGapController::storeGap() const
{
    return m_store ? m_store->values().value(GapSetting).toInt() : 0;
}
void WindowGapController::setAvailable(bool available)
{
    if (m_available == available)
        return;
    m_available = available;
    m_wasAvailable = m_wasAvailable || available;
    Q_EMIT availableChanged();
}
void WindowGapController::hostReady()
{
    // The host can have ended the draft, also without the end of the connection.
    m_previewed = false;
    sync();
    read();
}
void WindowGapController::hostLost()
{
    ++m_generation;
    m_reading = false;
    m_previewed = false;
    setAvailable(false);
}
void WindowGapController::storeChanged()
{
    const int gap = storeGap();
    const bool wasEditing = std::exchange(m_editing, m_store->editing());
    const bool applied = !m_store->dirty() && gap != m_savedGap;
    if (applied)
        m_savedGap = gap;
    const bool moved = std::exchange(m_gap, gap) != gap;
    if (m_neverRead && !m_store->neverRead()) {
        // The first values of the file, not a change of the user. As at the start, the compositor has the word. When
        // the store had the file before, the difference is an edit of the user, as with each other save.
        m_neverRead = false;
        m_unreadable = false;
        adopt();
        return;
    }
    const bool ended = wasEditing && !m_editing;
    if (m_adopting)
        return;
    if (!moved && !applied && !ended) {
        // The draft of another setting can be over. The store tells it before the end of its own work, so wait for
        // that.
        if (m_isRefused)
            QMetaObject::invokeMethod(this, &WindowGapController::adopt, Qt::QueuedConnection);
        return;
    }
    // The first compositor has the word over a setting that was there before it. Later, an edit of the file counts also
    // while the compositor is away.
    m_unsaved = m_unsaved || (applied && (m_wasAvailable || wasEditing));
    if (applied)
        m_isSaving = false;
    sync();
    // The answer shows the value that the compositor took, or the old one when it refused. After a preview, it also
    // brings the value of another program that came in that time.
    if (!isDraft())
        read();
}
void WindowGapController::sync()
{
    if (m_unsaved && !m_isSaving)
        save();
    if (isDraft()) {
        preview();
    } else if (m_previewed) {
        endPreview();
    }
}
void WindowGapController::save()
{
    m_isSaving = true;
    m_settings->set(this, {{CompositorGap, m_savedGap}},
                    [this, number = ++m_saves](const PhosphorIpc::IpcReply& reply) {
                        if (number != m_saves)
                            return;
                        m_isSaving = false;
                        if (PlacementSettings::isForLater(reply)) {
                            // The next connection or the unlock sends it again.
                            retryAfterTimeout(reply);
                            return;
                        }
                        m_unsaved = false;
                        m_isRefused = reply.isError();
                        if (m_isRefused)
                            qCWarning(lcWindowGap)
                                << "The compositor did not take the gap:" << reply.errorCode << reply.errorMessage;
                    });
}
void WindowGapController::preview()
{
    m_previewed = true;
    m_settings->preview(this, {{CompositorGap, m_gap}},
                        [this, number = ++m_previews](const PhosphorIpc::IpcReply& reply) {
                            if (number != m_previews)
                                return;
                            m_isBusy = PlacementSettings::isBusy(reply);
                            if (m_isBusy)
                                m_busyRetry.start();
                            // The answer that did not come in time can be BUSY too.
                            retryAfterTimeout(reply);
                        });
}
void WindowGapController::endPreview()
{
    m_settings->endPreview(this, [this, number = ++m_previews](const PhosphorIpc::IpcReply& reply) {
        if (number != m_previews)
            return;
        if (PlacementSettings::isForLater(reply))
            retryAfterTimeout(reply);
        else
            m_previewed = false;
    });
}
void WindowGapController::retryAfterTimeout(const PhosphorIpc::IpcReply& reply)
{
    if (!PlacementSettings::isTimeout(reply))
        return;
    sync();
    read();
}
void WindowGapController::read()
{
    m_reading = true;
    m_settings->get(this, {CompositorGap}, [this, generation = ++m_generation](const PhosphorIpc::IpcReply& reply) {
        if (generation != m_generation)
            return;
        if (PlacementSettings::isTimeout(reply)) {
            // A busy compositor still has the value.
            read();
            return;
        }
        m_reading = false;
        const QJsonValue gap = reply.result.toObject().value(CompositorGap);
        if (!gap.isDouble()) {
            setAvailable(false);
            return;
        }
        m_compositorGap = gap.toInt();
        setAvailable(true);
        // A change of another program ends the preview in the compositor.
        if (isDraft() && m_compositorGap != m_gap)
            sync();
        adopt();
    });
}
void WindowGapController::adopt()
{
    // While a preview is open, the setting is the draft of the user. While
    // the store cannot read its file, its values are not the user's. While the
    // compositor misses a change, its value is old.
    if (!m_store || !m_available || m_reading || m_unsaved || m_previewed || m_store->unreadable())
        return;
    // Appearance stays open after an apply. When the compositor refused that value, the store saves the one that is in
    // effect. It saves each setting together, so this waits until the user has no draft.
    const bool isEditing = m_store->editing();
    if (isEditing && (!m_isRefused || m_store->dirty()))
        return;
    if (m_compositorGap != storeGap()) {
        QScopedValueRollback guard(m_adopting, true);
        if (!m_store->setValue(GapSetting, m_compositorGap))
            return;
        if (isEditing && !m_store->saveProgramChange()) {
            // The file was not written. The value must not stay as a draft that the user did not make.
            m_store->revertPreview();
            return;
        }
    }
    m_isRefused = false;
}
}
