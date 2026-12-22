// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDBusConnection>
#include <QObject>
#include <QPointer>
#include <QString>

namespace PhosphorTheme {
class AppearanceStore;
}
namespace PhosphorShellApp {

/**
 * @brief The gap between windows: the bridge between Appearance and the compositor.
 *
 * The compositor owns the value (`innerGap` of `org.phosphor_works.Placement.Settings`). The setting `gap` of the
 * appearance store is its mirror, so that a change is a step of the Appearance preview, with Apply and Revert. A
 * change of the setting goes to the compositor. A value that another program gave the compositor comes back to the
 * setting, but not while a preview is open. Without a compositor that has the value, `available` is false and
 * Appearance hides the control.
 *
 * The compositor saves each value that it gets, also the draft of a preview. So the end of the preview must reach it,
 * also when its service was away at that time, and the end of the shell calls `dropDraft`.
 */
class WindowGapController final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool available READ available NOTIFY availableChanged)
public:
    explicit WindowGapController(PhosphorTheme::AppearanceStore* store, QObject* parent = nullptr);
    WindowGapController(PhosphorTheme::AppearanceStore* store, const QDBusConnection& bus, const QString& service,
                        QObject* parent = nullptr);
    [[nodiscard]] bool available() const noexcept
    {
        return m_available;
    }
    /// Gives the compositor the saved gap again when a preview is open. For the end of the shell, which ends the
    /// preview with no change of the store.
    void dropDraft();
Q_SIGNALS:
    void availableChanged();
private Q_SLOTS:
    void read();

private:
    void storeChanged();
    void compositorAway();
    void send(int gap);
    void adopt();
    void setAvailable(bool available);
    [[nodiscard]] int storeGap() const;

    QPointer<PhosphorTheme::AppearanceStore> m_store;
    QDBusConnection m_bus;
    QString m_service;
    bool m_available = false;
    // The last value of the store, to see its changes.
    int m_gap = 0;
    int m_savedGap = 0;
    bool m_editing = false;
    // The store could not read its file, so its values are not the user's.
    bool m_unreadable = false;
    // The compositor can hold a value of a preview that is not saved.
    bool m_draftSent = false;
    // The compositor was away while it could hold a draft: its next answer
    // is not a choice of the user, and the store has the word once.
    bool m_resend = false;
    // The last value of the compositor. It counts only while no read runs.
    int m_compositorGap = 0;
    bool m_reading = false;
    bool m_adopting = false;
    // Only the answer of the last read counts: it was asked after each value
    // that this object sent.
    quint64 m_generation = 0;
};
}
