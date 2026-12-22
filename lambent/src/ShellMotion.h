// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorAnimation/CurveRegistry.h>
#include <PhosphorAnimation/PhosphorProfileRegistry.h>
#include <PhosphorAnimation/QtQuickClockManager.h>

#include <QDBusConnection>
#include <QObject>
#include <QString>
#include <QVariant>

#include <optional>

QT_BEGIN_NAMESPACE
class QDBusVariant;
QT_END_NAMESPACE

namespace PhosphorShellApp {

// The shell's motion root: the process-wide profile registry behind every
// `PhosphorMotionAnimation { profile: "shell.<name>" }` in the chrome, and
// the session's reduced-motion preference. Exposed to QML as the
// `ShellMotion` context property (the ShellEffects precedent); shell.qml
// binds `Motion.reducedMotion` to `reducedMotion`.
//
// Registry: the settings app and the editor build theirs through
// AnimationBootstrap, which also runs the JSON loaders for user-authored
// profiles. The shell owns only the motion primitives it draws with
// (`shell.settle`), so it constructs the registries directly and registers those
// under the seed owner tag; a user JSON at the same path still wins
// through the registry's two-layer resolve. Must outlive the QML engine:
// Behavior bindings keep registry handles.
//
// Reduced motion: read from the settings portal (org.freedesktop.portal
// .Settings) so it follows the session whatever desktop hosts it, with
// `PHOSPHOR_REDUCED_MOTION=1` as the override for a harness. The standard
// freedesktop portal key is `org.freedesktop.appearance / reduced-motion`
// (uint32: 0 = no preference, 1 = reduced motion). GNOME exposes
// `org.gnome.desktop.interface / enable-animations`. Both keys are watched
// for live changes.
class ShellMotion : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool reducedMotion READ reducedMotion NOTIFY reducedMotionChanged)

public:
    explicit ShellMotion(QObject* parent = nullptr);
    ShellMotion(const QDBusConnection& bus, QString portalService, QObject* parent = nullptr);
    ~ShellMotion() override;

    [[nodiscard]] bool reducedMotion() const;

    /// The registered profile paths, for the host and for tests.
    static QString settlePath();

    [[nodiscard]] PhosphorAnimation::PhosphorProfileRegistry* profileRegistry();
    [[nodiscard]] PhosphorAnimation::CurveRegistry* curveRegistry();

    /// Publish the registries and the clock manager as the QML defaults.
    /// Idempotent; `unpublish` clears them (call before the engine dies).
    void publish();
    void unpublish();

    /// Interpret one portal setting. Returns the reduced-motion verdict it
    /// implies, or an empty optional when the key is not a motion key.
    static std::optional<bool> reducedMotionFor(const QString& ns, const QString& key, const QVariant& value);

    /// Apply one portal setting reply or change event and recompute
    /// `reducedMotion`. `org.freedesktop.appearance / reduced-motion` takes
    /// precedence over `org.gnome.desktop.interface / enable-animations`.
    void applyPortalSetting(const QString& ns, const QString& key, const QVariant& value);

Q_SIGNALS:
    void reducedMotionChanged();

private Q_SLOTS:
    void onSettingChanged(const QString& ns, const QString& key, const QDBusVariant& value);

private:
    void registerProfiles();
    void readPortal();
    void readPortalKey(const QString& ns, const QString& key, const QString& method, quint64 generation);
    [[nodiscard]] quint64 generationFor(const QString& ns, const QString& key) const;
    void setReducedMotion(bool reduced);

    QDBusConnection m_bus;
    QString m_portalService;
    PhosphorAnimation::CurveRegistry m_curves;
    PhosphorAnimation::PhosphorProfileRegistry m_profiles;
    PhosphorAnimation::QtQuickClockManager m_clocks;
    std::optional<bool> m_appearanceReducedMotion;
    std::optional<bool> m_gnomeReducedMotion;
    quint64 m_appearanceGeneration = 0;
    quint64 m_gnomeGeneration = 0;
    bool m_reducedMotion = false;
    bool m_published = false;
};

} // namespace PhosphorShellApp
