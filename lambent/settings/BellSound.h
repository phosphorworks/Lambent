// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

class QProcess;

namespace PhosphorShellApp {

/// Plays the sound of the system bell, for the bell itself and for the button that lets the user hear it.
class BellSound final : public QObject
{
    Q_OBJECT

public:
    explicit BellSound(QObject* parent = nullptr);
    /// Stops the sound.
    ~BellSound() override;

    /// The file that the bell plays: @p configuredPath when it is the full path of a file, or the bell of the sound
    /// theme in @p folders. It is empty when there is none.
    [[nodiscard]] static QString resolve(const QString& configuredPath, const QStringList& folders);
    /// The folders of the sound themes, from the XDG data paths.
    [[nodiscard]] static QStringList themeFolders();

    /// Plays @p soundFile and does not wait for the end. With no file, a program with a sound theme of its own plays
    /// its bell. False while a sound plays, and when no program can play it.
    bool play(const QString& soundFile);

private:
    QPointer<QProcess> m_player;
};

} // namespace PhosphorShellApp
