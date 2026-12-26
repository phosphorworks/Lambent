// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDBusConnection>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QVariantList>

class QDBusVariant;
namespace PhosphorTheme {
class AppearanceStore;
}
namespace PhosphorShellApp {

class ColorModeController final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QString mode READ mode NOTIFY changed)
    // The portal frontend answers: a choice of "follow system" can be made.
    Q_PROPERTY(bool systemAvailable READ systemAvailable NOTIFY changed)
    // systemDark is the mode of the system. False while the shell has a mode
    // of its own (the value that it reads then can be its own), while a
    // choice of "follow system" waits for its answer, while the frontend does
    // not answer, and while no settings backend has the key.
    Q_PROPERTY(bool systemKnown READ systemKnown NOTIFY changed)
    Q_PROPERTY(bool systemDark READ systemDark NOTIFY changed)
    Q_PROPERTY(bool effectiveDark READ effectiveDark NOTIFY changed)
    Q_PROPERTY(bool previewActive READ previewActive NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
public:
    explicit ColorModeController(PhosphorTheme::AppearanceStore* store, QObject* parent = nullptr);
    ColorModeController(PhosphorTheme::AppearanceStore* store, const QDBusConnection& bus, const QString& service,
                        QObject* parent = nullptr);
    QString mode() const;
    /// The file with the color mode has a mistake or cannot be read, so no change is saved.
    bool isFileFaulty() const;
    bool systemAvailable() const
    {
        return m_reachable;
    }
    bool systemKnown() const;
    bool systemDark() const
    {
        return m_systemDark;
    }
    bool effectiveDark() const;
    bool previewActive() const;
    QString error() const;
    Q_INVOKABLE bool setMode(const QString& mode);
    Q_INVOKABLE void refresh();
Q_SIGNALS:
    void changed();
private Q_SLOTS:
    void settingChanged(const QString& group, const QString& key, const QDBusVariant& value);

private:
    void notifyChanged();
    bool followsSystem() const;
    void sendReadCall(const QString& method, quint64 generation, bool choosing);
    void acceptScheme(const QVariant& value, bool fromRead);
    // What the read that a choice of "follow system" waits for found.
    enum class SystemMode {
        Found, // a mode of the system
        None, // no settings backend has one
        Unknown, // the frontend did not answer
    };
    void endSystemChoice(SystemMode mode);
    void syncAppearance();
    void setUnavailable(const QString& error);
    void readFailed(const QString& errorName, bool choosing);
    void setChoiceEnd(const QString& mode, bool dark);
    QPointer<PhosphorTheme::AppearanceStore> m_store;
    QDBusConnection m_bus;
    QString m_service;
    // The portal frontend answered with a value, and why it did not.
    bool m_reachable = false;
    QString m_frontendError;
    // A read while the shell followed the system found no settings backend
    // that has the key. A value that comes while it follows clears it, a
    // read or a signal: one that comes while the shell has a mode of its own
    // can be its own.
    bool m_noSystemBackend = false;
    // m_systemDark came while the shell followed the system.
    bool m_systemKnown = false;
    bool m_systemDark = false;
    bool m_syncing = false;
    bool m_followsSystem = false;
    // The user chose "follow system" while the shell had a mode of its own.
    // The value that the controller holds is then the shell's own, so the
    // choice waits for a read that the system answers.
    bool m_systemChoicePending = false;
    // The read of the choice failed (Unknown). The choice keeps its context,
    // and the next answer of the system finishes it, a read or a signal.
    bool m_choiceUnfinished = false;
    bool m_darkBeforeSystemChoice = true;
    // The change to "follow system" brought back what is saved (the end of a
    // preview, or a Revert), and was no choice of the user.
    bool m_choiceRestoresSaved = false;
    // The choice made the draft of a preview differ from what is saved.
    bool m_choiceStartedDirty = false;
    bool m_wasEditing = false;
    // The store before its last change: a Revert or a Discard changes the
    // values back to what is saved, and an Apply saves them as they are.
    bool m_wasDirty = false;
    QVariantMap m_lastValues;
    quint64 m_generation = 0;
    QVariantList m_snapshot;
};
}
