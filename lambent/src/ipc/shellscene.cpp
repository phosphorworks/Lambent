// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/ShellScene.h"

#include <PhosphorServiceSni/TrayItems.h>
#include <PhosphorShell/ShellEngine.h>

#include <QMetaMethod>

Q_LOGGING_CATEGORY(lcShellIpc, "lambent.ipc")

namespace PhosphorShellApp {

ShellScene::ShellScene(std::move_only_function<bool() const> holdsLock)
    : m_holdsLock(std::move(holdsLock))
{
}

ShellScene::~ShellScene() = default;

QList<QByteArrayView> ShellScene::functions()
{
    return {"showPanel",      "togglePanel",      "hidePanel",       "openLauncher", "openAppWindows",
            "showCheatsheet", "toggleCheatsheet", "hideCheatsheet",  "showOverview", "toggleOverview",
            "closeDrawer",    "lockSession",      "activateTrayApp", "showTrayMenu"};
}

void ShellScene::attach(QObject* scene)
{
    const bool isOther = m_scene != scene;
    if (isOther) {
        changeOpenSurface({});
        changeTray(nullptr);
    }
    m_scene = scene;
    if (isOther) {
        Q_EMIT sceneChanged();
    }
    if (!scene) {
        return;
    }
    const QMetaObject* meta = scene->metaObject();
    for (const QByteArrayView function : functions()) {
        bool found = false;
        for (int i = 0; i < meta->methodCount() && !found; ++i) {
            found = meta->method(i).nameView() == function;
        }
        if (!found) {
            qCCritical(lcShellIpc) << "the scene of the shell has no function" << function.toByteArray();
        }
    }
}

void ShellScene::detach(QObject* scene)
{
    if (m_scene == scene) {
        m_scene.clear();
        changeOpenSurface({});
        changeTray(nullptr);
        Q_EMIT sceneChanged();
    }
}

bool ShellScene::hasScene() const
{
    return !m_scene.isNull();
}

void ShellScene::setSceneLocked(QObject* scene, bool locked)
{
    if (scene && m_scene == scene) {
        m_sceneLocked = locked;
        tellLocked();
    }
}

void ShellScene::setLockInUse(QObject* scene, bool inUse)
{
    if (!scene || m_scene != scene || m_lockInUse == inUse) {
        return;
    }
    m_lockInUse = inUse;
    Q_EMIT lockInUseChanged();
    // The process can hold the lock for longer than the scene is locked.
    tellLocked();
}

void ShellScene::setOpenSurface(QObject* scene, const QString& id, const QString& page, const QString& output)
{
    if (scene && m_scene == scene) {
        changeOpenSurface({.id = id, .page = page, .output = output});
    }
}

const OpenSurface& ShellScene::openSurface() const
{
    return m_openSurface;
}

void ShellScene::changeOpenSurface(OpenSurface surface)
{
    if (m_openSurface != surface) {
        m_openSurface = std::move(surface);
        Q_EMIT openSurfaceChanged();
    }
}

bool ShellScene::lockInUse() const
{
    return m_lockInUse;
}

void ShellScene::setLockState(QObject* scene, int state, bool supported)
{
    if (scene && m_scene == scene && (m_lockState != state || m_lockSupported != supported)) {
        m_lockState = state;
        m_lockSupported = supported;
        Q_EMIT lockStateChanged();
    }
}

int ShellScene::lockState() const
{
    return m_lockState;
}

bool ShellScene::lockSupported() const
{
    return m_lockSupported;
}

void ShellScene::setTray(QObject* scene, QObject* tray)
{
    if (scene && m_scene == scene) {
        changeTray(qobject_cast<PhosphorServiceSni::TrayItems*>(tray));
    }
}

PhosphorServiceSni::TrayItems* ShellScene::tray() const
{
    return m_tray;
}

void ShellScene::changeTray(PhosphorServiceSni::TrayItems* tray)
{
    if (m_tray != tray) {
        m_tray = tray;
        Q_EMIT trayChanged();
    }
}

void ShellScene::setCompositorLocked(bool locked)
{
    m_compositorLocked = locked;
    tellLocked();
}

void ShellScene::tellLocked()
{
    if (m_toldLocked != isLocked()) {
        m_toldLocked = !m_toldLocked;
        Q_EMIT lockedChanged();
    }
}

bool ShellScene::isLocked() const
{
    // The last two count without a scene. After a reload that fails while the
    // session is locked, this process holds the lock and no scene tells it.
    return m_sceneLocked || m_compositorLocked || m_holdsLock();
}

void ShellScene::requestReload()
{
    Q_EMIT reloadRequested();
}

void holdReloadsWhileLocked(PhosphorShell::ShellEngine& engine, const ShellScene& scene)
{
    const auto sync = [&engine, &scene] {
        engine.setReloadHeld(scene.lockInUse());
    };
    QObject::connect(&scene, &ShellScene::lockInUseChanged, &engine, sync);
    // The hold stays over a rebuild. A new scene tells its own state, and this
    // line makes sure that the engine has it.
    QObject::connect(&engine, &PhosphorShell::ShellEngine::reloaded, &engine, sync);
    sync();
}

void runAfterReload(PhosphorShell::ShellEngine& engine, std::function<void()> work)
{
    if (!engine.isReloadPending()) {
        work();
        return;
    }
    // After a build that fails, nothing can show until the next one that works.
    QObject::connect(&engine, &PhosphorShell::ShellEngine::reloaded, &engine, std::move(work),
                     Qt::SingleShotConnection);
}

} // namespace PhosphorShellApp
