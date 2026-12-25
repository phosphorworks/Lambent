// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ipc/ShellIpcTarget.h"

#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

namespace PhosphorShellApp {

/// `filepicker`: the file dialog of the shell.
class FilePickerIpcTarget final : public ShellIpcTarget
{
    Q_OBJECT
public:
    explicit FilePickerIpcTarget(const ShellIpcContext& context);
    Q_INVOKABLE void open(const QString& path, const QString& title, bool multiple);
    Q_INVOKABLE void save(const QString& path, const QString& fileName, const QString& title);
    Q_INVOKABLE void saveFiles(const QString& path, const QStringList& files, const QString& title);
    Q_INVOKABLE void folder(const QString& path, const QString& title);
    Q_INVOKABLE void close();
    /// No file names and no paths: they are private.
    Q_INVOKABLE QVariantMap status() const;

private:
    void openDialog(const QString& mode, const QString& path, const QString& title, bool multiple,
                    const QString& fileName);
};

/// `globalshortcuts`: the dialog of an app that asks for shortcuts.
class GlobalShortcutsIpcTarget : public ShellIpcTarget
{
    Q_OBJECT
public:
    explicit GlobalShortcutsIpcTarget(const ShellIpcContext& context);
    Q_INVOKABLE QVariantMap status() const;
    Q_INVOKABLE QVariantList shortcuts() const;
    Q_INVOKABLE void cancel();

protected:
    GlobalShortcutsIpcTarget(const ShellIpcContext& context, const QList<PhosphorIpc::IpcFunctionInfo>& more);
};

/// `globalshortcuts` in test mode. These functions answer the dialog in place
/// of the user, which is the consent that the portal asks for. So no normal
/// shell has them.
class GlobalShortcutsTestIpcTarget final : public GlobalShortcutsIpcTarget
{
    Q_OBJECT
public:
    explicit GlobalShortcutsTestIpcTarget(const ShellIpcContext& context);
    Q_INVOKABLE void setTrigger(const QString& id, const QString& trigger);
    Q_INVOKABLE void save();
};

} // namespace PhosphorShellApp
