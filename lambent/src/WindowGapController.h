// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QObject>
#include <QPointer>
#include <QTimer>

namespace PhosphorIpc {
struct IpcReply;
}
namespace PhosphorTheme {
class AppearanceStore;
}
namespace PhosphorShellApp {
class PlacementSettings;

/**
 * @brief The gap between windows: the bridge between Appearance and the compositor.
 *
 * The compositor owns the value (`innerGap` of the target `settings` of its placement host). The setting `gap` of the
 * appearance store is its mirror, so that a change is a step of the Appearance preview, with Apply and Revert. A step
 * of the preview goes to the compositor as a preview, which it does not save. An applied value goes to it as a change
 * of the setting. A value that another program gave the compositor comes back to the setting, but not while a preview
 * is open or while the compositor misses a change of the user. Without a compositor that has the value, `available` is
 * false and Appearance hides the control.
 *
 * A change that the compositor misses is only in this object. When the shell starts again before the compositor has it,
 * the value of the compositor counts. It counts too for a change that comes before the first compositor.
 */
class WindowGapController final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool available READ available NOTIFY availableChanged)
public:
    /// Both have to live as long as this object.
    WindowGapController(PhosphorTheme::AppearanceStore* store, PlacementSettings* settings, QObject* parent = nullptr);
    [[nodiscard]] bool available() const noexcept
    {
        return m_available;
    }
Q_SIGNALS:
    void availableChanged();

private:
    void hostReady();
    void hostLost();
    void storeChanged();
    /// Gives the compositor what it misses of the store: the applied value, the draft, or the end of the draft.
    void sync();
    void save();
    void preview();
    void endPreview();
    void retryAfterTimeout(const PhosphorIpc::IpcReply& reply);
    void read();
    void adopt();
    void setAvailable(bool available);
    [[nodiscard]] int storeGap() const;
    /// Whether the preview of the user has another gap than the saved one.
    [[nodiscard]] bool isDraft() const
    {
        return m_editing && m_gap != m_savedGap;
    }

    QPointer<PhosphorTheme::AppearanceStore> m_store;
    QPointer<PlacementSettings> m_settings;
    bool m_available = false;
    // The compositor had the value at some time since the start.
    bool m_wasAvailable = false;
    // The last value of the store, to see its changes.
    int m_gap = 0;
    // The last value that the store saved.
    int m_savedGap = 0;
    bool m_editing = false;
    // The store cannot read its file.
    bool m_unreadable = false;
    // It could not read the file since the start, so its values are not the user's.
    bool m_neverRead = false;
    // The user applied a value, and the compositor did not confirm it yet.
    bool m_unsaved = false;
    // The saved value is on its way to the compositor, so it does not go out a second time.
    bool m_isSaving = false;
    // The compositor can show a draft of this object.
    bool m_previewed = false;
    // The compositor refused the draft, because another program has a preview. The end of that preview gives no signal
    // when no value changes, so the timer sends the draft again too.
    bool m_isBusy = false;
    QTimer m_busyRetry;
    // The compositor refused the value that the store has as the applied one.
    bool m_isRefused = false;
    // Only the answer to the last change counts. So a timeout of many calls sends each of them one time.
    quint64 m_saves = 0;
    quint64 m_previews = 0;
    // The last value of the compositor. It counts only while no read runs.
    int m_compositorGap = 0;
    bool m_reading = false;
    bool m_adopting = false;
    // Only the answer of the last read counts: it was asked after each value
    // that this object sent.
    quint64 m_generation = 0;
};
}
