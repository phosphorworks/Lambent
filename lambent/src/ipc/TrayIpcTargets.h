// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ipc/StatusIpcTarget.h"

#include <QJsonArray>

namespace PhosphorShellApp {

/// `tray`: the background apps. They come from the scene, because only a shell that shows them may take them: an app
/// that finds a tray can close its window.
class TrayIpcTarget final : public StatusIpcTarget
{
    Q_OBJECT
public:
    explicit TrayIpcTarget(const ShellIpcContext& context);
    [[nodiscard]] QJsonObject status() const override;
    [[nodiscard]] Q_INVOKABLE QJsonArray list() const;
    Q_INVOKABLE void activate(const QString& key);
    Q_INVOKABLE void menu(const QString& key, const QString& output = {});

Q_SIGNALS:
    void listChanged(const QJsonObject& state);

private:
    void follow();
    /// True when the tray has no app with the key. The error is sent.
    bool appMissing(const QString& key);

    QMetaObject::Connection m_itemsChanged;
    QueryEvent* m_listEvent = nullptr;
};

/// `clipboard`: the history of the clipboard. No function and no event has a text of it.
class ClipboardIpcTarget final : public StatusIpcTarget
{
    Q_OBJECT
public:
    explicit ClipboardIpcTarget(const ShellIpcContext& context);
    [[nodiscard]] QJsonObject status() const override;
    Q_INVOKABLE void show(const QString& output = {});
    Q_INVOKABLE void clear(bool confirm = false);
};

} // namespace PhosphorShellApp
