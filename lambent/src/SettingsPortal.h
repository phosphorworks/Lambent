// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "AppearanceSnapshot.h"

#include <QDBusMessage>
#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVariant>

#include <array>
#include <optional>

class QDBusVariant;
class QTimer;

namespace PhosphorShellApp {

class AppearancePublisher;
class PortalDesktopHost;

/// D-Bus `org.freedesktop.impl.portal.Settings` backend, version 1.
///
/// It serves four keys of the namespace `org.freedesktop.appearance`, from
/// the published appearance:
///
/// - `color-scheme` (`u`): 1 for dark, 2 for light. Not served while the
///   shell follows the system: the shell reads this key through the
///   frontend, and would read its own value. Not served either while a
///   preview drafts the other choice. A draft announces nothing, so a
///   client keeps the value that it was told until Apply, unless it reads
///   the key or another backend announces it.
/// - `accent-color` (`(ddd)`): the `primary` role, sRGB, each channel 0 to 1.
/// - `contrast` (`u`): 0 for no preference, 1 for higher contrast.
/// - `reduced-motion` (`u`): 0 for no preference, 1 for reduced motion.
///
/// The frontend (xdg-desktop-portal) asks each Settings backend of the
/// session in the order of `portals.conf`. `Read` takes the first backend
/// that has the key, so a key that is not served here comes from the next
/// backend. The frontend also sends on `SettingChanged` of every backend,
/// with no check of that order. Thus:
///
/// - When a key stops being served, the portal reads the next value through
///   the frontend (`ReadOne`, with `Read` fallback on v1). It announces that
///   value if it differs. When no backend has the key, the portal announces
///   the unset value. That value is `0` for `color-scheme`, `contrast`, and
///   `reduced-motion`, and an out-of-range RGB tuple for `accent-color`.
/// - When another backend announces a value for a key that is served here,
///   the portal announces its own value again.
class SettingsPortal : public QObject
{
    Q_OBJECT
public:
    static constexpr const char* kSettingsInterface = "org.freedesktop.impl.portal.Settings";
    static constexpr const char* kAppearanceNamespace = "org.freedesktop.appearance";
    static constexpr const char* kColorSchemeKey = "color-scheme";
    static constexpr const char* kAccentColorKey = "accent-color";
    static constexpr const char* kContrastKey = "contrast";
    static constexpr const char* kReducedMotionKey = "reduced-motion";
    static constexpr const char* kNotFoundError = "org.freedesktop.portal.Error.NotFound";
    static constexpr quint32 kVersion = 1;
    /// The most announcements of one key in answer to other backends within
    /// kReassertWindowMs. A second program that answers back cannot make an
    /// endless exchange. When the limit holds an answer back, one answer
    /// comes when the window is over, so the last word is the served value.
    static constexpr int kMaxReasserts = 5;
    static constexpr qint64 kReassertWindowMs = 1000;

    /// The values that the portal serves, as plain data. An empty one is
    /// not served.
    struct Values
    {
        std::optional<quint32> colorScheme;
        std::optional<std::array<double, 3>> accentColor;
        std::optional<quint32> contrast;
        std::optional<quint32> reducedMotion;
        bool operator==(const Values&) const = default;
    };
    [[nodiscard]] static Values valuesOf(const std::optional<AppearanceSnapshot>& snapshot);
    /// The namespace filter of `ReadAll`, as the frontend has it: no pattern
    /// or an empty pattern matches all, a pattern matches its own name, and
    /// a trailing `*` matches each name that starts with the text before it.
    [[nodiscard]] static bool namespaceMatches(const QStringList& patterns, const QString& name);

    /// `host` and `publisher` outlive the portal.
    SettingsPortal(PortalDesktopHost* host, AppearancePublisher* publisher, QObject* parent = nullptr);
    /// `frontendService` is the bus name of the frontend, for a test.
    SettingsPortal(PortalDesktopHost* host, AppearancePublisher* publisher, QString frontendService,
                   QObject* parent = nullptr);
    ~SettingsPortal() override;

    /// Adds the interface to the host. False when the host is null.
    bool registerPortal();

    /// Waits until the reads of inherited values have their answers, and
    /// their announcements are out: at most `timeoutMs`, in a local event
    /// loop. For a clean shutdown, after the appearance is withdrawn. True
    /// when nothing is pending.
    bool settle(int timeoutMs);

    /// Another length of the re-assert window, for a test.
    void setReassertWindowForTest(qint64 milliseconds);

    static void registerDBusTypes();

Q_SIGNALS:
    /// No read of an inherited value is pending any more.
    void settled();

private Q_SLOTS:
    void frontendSettingChanged(const QString& group, const QString& key, const QDBusVariant& value);

private:
    enum Key {
        ColorScheme,
        AccentColor,
        Contrast,
        ReducedMotion,
        KeyCount,
    };
    [[nodiscard]] Values served() const;
    [[nodiscard]] static std::optional<QVariant> valueOf(const Values& values, Key key);
    [[nodiscard]] static QString keyName(Key key);
    /// The value of a key that no backend has, as the clients see it.
    [[nodiscard]] static QVariant unsetValue(Key key);
    bool handleCall(const QDBusMessage& message);
    void update();
    void announce(Key key, const QVariant& value);
    void emitChanged(Key key, const QVariant& value);
    void announceInherited(Key key, const QVariant& last);
    void readInherited(Key key, const QVariant& last, quint64 generation, const QString& method);
    void reassert(Key key);

    struct KeyState
    {
        /// The value of this portal that the clients were told last. Empty
        /// while the key is not served, or the host is off the bus.
        std::optional<QVariant> told;
        /// The value told before that one, whose copy from the frontend can
        /// still arrive.
        std::optional<QVariant> echo;
        /// Counts the announcements and the reads. An answer to an earlier
        /// read is dropped.
        quint64 generation = 0;
        QElapsedTimer window;
        int reasserts = 0;
        QTimer* catchUp = nullptr;
    };

    QPointer<PortalDesktopHost> m_host;
    QPointer<AppearancePublisher> m_publisher;
    QString m_frontendService;
    bool m_attached = false;
    std::array<KeyState, KeyCount> m_keys;
    int m_pendingReads = 0;
    qint64 m_reassertWindowMs = kReassertWindowMs;
};

} // namespace PhosphorShellApp
