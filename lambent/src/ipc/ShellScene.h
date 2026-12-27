// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorWayland/SessionLock.h>

#include <QByteArrayView>
#include <QList>
#include <QLoggingCategory>
#include <QMetaObject>
#include <QObject>
#include <QPointer>

#include <functional>
#include <optional>

namespace PhosphorShell {
class ShellEngine;
}
namespace PhosphorServiceSni {
class TrayItems;
}

Q_DECLARE_LOGGING_CATEGORY(lcShellIpc)

namespace PhosphorShellApp {

/// The surface that the user opened. Each text is empty when there is none.
struct OpenSurface
{
    /// The ID of the drawer in the scene, or cheatsheet, dashboard or appearance.
    QString id;
    QString page;
    /// The name of the monitor. It is empty for the overview of the compositor, which is on every one.
    QString output;

    bool operator==(const OpenSurface&) const = default;
};

/// What the IPC targets know of the QML scene, and how they reach it.
///
/// The targets belong to the process. The scene goes away and comes back when
/// the shell reloads, for example after a change of the bar edge. So the scene
/// gives this object one QObject with the functions that open and close its
/// surfaces, and the lock state of the session. shell.qml does that through
/// the context property `ShellScene`.
///
/// Each function of the scene returns true when it did its work. False means
/// that the scene refused: the caller finds the reason in isLocked() and in
/// the state of the popouts.
class ShellScene : public QObject
{
    Q_OBJECT
public:
    /// @p holdsLock tells whether this process holds the lock of the session.
    explicit ShellScene(
        std::move_only_function<bool() const> holdsLock = &PhosphorWayland::SessionLock::canCreateSurfaces);
    ~ShellScene() override;

    /// The functions that the targets call. attach() reports a scene that does
    /// not have one of them.
    [[nodiscard]] static QList<QByteArrayView> functions();

    /// Takes @p scene in place of the last one.
    Q_INVOKABLE void attach(QObject* scene);
    /// Forgets @p scene. Another scene that is attached stays.
    Q_INVOKABLE void detach(QObject* scene);
    [[nodiscard]] bool hasScene() const;

    /// The lock state of @p scene. It stays when the scene goes away, until
    /// the next scene gives its own, so only the attached scene can set it.
    Q_INVOKABLE void setSceneLocked(QObject* scene, bool locked);
    /// True from the lock request of @p scene until its lock surfaces are gone
    /// and no other request waits, which can be later than the end of the lock.
    Q_INVOKABLE void setLockInUse(QObject* scene, bool inUse);
    [[nodiscard]] bool lockInUse() const;
    /// The step of the lock screen of @p scene, as LockService::State, and whether the compositor can lock.
    Q_INVOKABLE void setLockState(QObject* scene, int state, bool supported);
    /// A LockService::State. Without a scene it is the last one.
    [[nodiscard]] int lockState() const;
    [[nodiscard]] bool lockSupported() const;
    /// The logout that `requestLogout` of @p scene started goes on. With an @p app, that app stopped it.
    Q_INVOKABLE void tellLogout(QObject* scene, bool goesOn, const QString& app);
    /// The surface that is open in @p scene. Nothing is open without a scene.
    Q_INVOKABLE void setOpenSurface(QObject* scene, const QString& id, const QString& page, const QString& output);
    [[nodiscard]] const OpenSurface& openSurface() const;
    /// The background apps that @p scene shows, or null when it shows none.
    Q_INVOKABLE void setTray(QObject* scene, QObject* tray);
    [[nodiscard]] PhosphorServiceSni::TrayItems* tray() const;
    /// The lock state of the compositor, where it tells one. The session is
    /// locked when either of them says so, or when this process holds the lock
    /// of the session: after a reload that fails there is no scene to ask.
    void setCompositorLocked(bool locked);
    [[nodiscard]] bool isLocked() const;
    /// Asks the owner of the scene to load it again. It works without a scene too, after a build that failed.
    void requestReload();

    /// Calls a function of the scene. Empty without a scene.
    template<typename... Arguments>
    std::optional<bool> ask(const char* function, const Arguments&... arguments) const
    {
        if (!m_scene) {
            return std::nullopt;
        }
        bool done = false;
        if (!QMetaObject::invokeMethod(m_scene.data(), function, Qt::DirectConnection, qReturnArg(done),
                                       arguments...)) {
            qCCritical(lcShellIpc) << "the scene of the shell has no usable function" << function;
            return std::nullopt;
        }
        return done;
    }

Q_SIGNALS:
    void lockInUseChanged();
    void logoutAnswered(bool goesOn, const QString& app);
    void openSurfaceChanged();
    /// tray() is another object.
    void trayChanged();
    void reloadRequested();
    /// isLocked() has another value.
    void lockedChanged();

private:
    void tellLocked();
    void changeOpenSurface(OpenSurface surface);
    void changeTray(PhosphorServiceSni::TrayItems* tray);

    QPointer<QObject> m_scene;
    std::move_only_function<bool() const> m_holdsLock;
    OpenSurface m_openSurface;
    QPointer<PhosphorServiceSni::TrayItems> m_tray;
    bool m_sceneLocked = false;
    bool m_lockInUse = false;
    int m_lockState = 0;
    bool m_lockSupported = false;
    bool m_compositorLocked = false;
    /// isLocked() at the last signal.
    bool m_toldLocked = false;
};

/// Makes each reload of @p engine wait while @p scene uses its lock, and runs
/// it after the unlock. A reload destroys the lock screen, and a build that fails
/// would leave none. @p scene must outlive @p engine.
void holdReloadsWhileLocked(PhosphorShell::ShellEngine& engine, const ShellScene& scene);

/// Runs @p work now, or after the reload of @p engine that waits. A reload closes each surface, also one that opened a
/// moment before.
void runAfterReload(PhosphorShell::ShellEngine& engine, std::function<void()> work);

} // namespace PhosphorShellApp
