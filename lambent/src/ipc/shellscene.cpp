// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/ShellScene.h"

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
    return {"showPanel",        "togglePanel",    "hidePanel",      "openLauncher",      "toggleEmoji",
            "openAppWindows",   "showStatusPage", "hideStatusPage", "hideNotifications", "showCheatsheet",
            "toggleCheatsheet", "hideCheatsheet", "showOverview",   "toggleOverview",    "hideOverview",
            "closeDrawer",      "lockSession"};
}

void ShellScene::attach(QObject* scene)
{
    m_scene = scene;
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
    }
}

void ShellScene::setCompositorLocked(bool locked)
{
    m_compositorLocked = locked;
}

bool ShellScene::isLocked() const
{
    // This process can hold the lock while the scene does not know it: a scene
    // that reloads while the session is locked starts with a new lock service.
    return m_sceneLocked || m_compositorLocked || m_holdsLock();
}

} // namespace PhosphorShellApp
