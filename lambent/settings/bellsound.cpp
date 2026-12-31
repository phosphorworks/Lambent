// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "BellSound.h"

#include <QDir>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QProcess>
#include <QStandardPaths>

#include <array>

namespace PhosphorShellApp {

namespace {

Q_LOGGING_CATEGORY(lcSystemBell, "lambent.systembell", QtWarningMsg)

constexpr std::array<QLatin1String, 6> kFreedesktopBellRelativePaths{{
    QLatin1String("freedesktop/stereo/bell.oga"),
    QLatin1String("freedesktop/stereo/bell.ogg"),
    QLatin1String("freedesktop/stereo/bell.wav"),
    QLatin1String("freedesktop/bell.oga"),
    QLatin1String("freedesktop/bell.ogg"),
    QLatin1String("freedesktop/bell.wav"),
}};

[[nodiscard]] bool isReadableRegularFile(const QString& path)
{
    if (path.isEmpty()) {
        return false;
    }
    const QFileInfo info(path);
    return info.exists() && info.isFile() && info.isReadable();
}

} // namespace

BellSound::BellSound(QObject* parent)
    : QObject(parent)
{
}

BellSound::~BellSound()
{
    if (!m_player) {
        return;
    }
    QProcess* const proc = m_player.data();
    m_player.clear();
    proc->disconnect(this);
    if (proc->state() != QProcess::NotRunning) {
        proc->terminate();
        if (!proc->waitForFinished(100)) {
            proc->kill();
            (void)proc->waitForFinished(100);
        }
    }
}

QString BellSound::resolve(const QString& configuredPath, const QStringList& folders)
{
    const QString trimmed = configuredPath.trimmed();
    if (QDir::isAbsolutePath(trimmed) && isReadableRegularFile(trimmed)) {
        return QFileInfo(trimmed).absoluteFilePath();
    }
    for (const QString& folder : folders) {
        if (folder.isEmpty()) {
            continue;
        }
        const QDir dir(folder);
        for (const QLatin1String rel : kFreedesktopBellRelativePaths) {
            const QString candidate = dir.filePath(QString(rel));
            if (isReadableRegularFile(candidate)) {
                return QFileInfo(candidate).absoluteFilePath();
            }
        }
    }
    return {};
}

QStringList BellSound::themeFolders()
{
    QStringList dirs;
    const auto appendUnique = [&dirs](const QString& path) {
        const QString cleaned = QDir::cleanPath(path);
        if (!cleaned.isEmpty() && !dirs.contains(cleaned)) {
            dirs.append(cleaned);
        }
    };

    const QStringList dataLocations = QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation);
    for (const QString& base : dataLocations) {
        appendUnique(base + QStringLiteral("/sounds"));
    }
    appendUnique(QStringLiteral("/usr/share/sounds"));
    return dirs;
}

bool BellSound::play(const QString& soundFile)
{
    if (m_player && m_player->state() != QProcess::NotRunning) {
        return false;
    }
    if (!soundFile.isEmpty() && (!QDir::isAbsolutePath(soundFile) || soundFile.startsWith(QLatin1Char('-')))) {
        qCWarning(lcSystemBell) << "Ignoring invalid sound path:" << soundFile;
        return false;
    }

    QString program;
    QStringList args;

    if (!soundFile.isEmpty()) {
        if (const QString pwPlay = QStandardPaths::findExecutable(QStringLiteral("pw-play")); !pwPlay.isEmpty()) {
            program = pwPlay;
            args = QStringList{QStringLiteral("--"), soundFile};
        }
    }
    if (program.isEmpty()) {
        if (const QString canberra = QStandardPaths::findExecutable(QStringLiteral("canberra-gtk-play"));
            !canberra.isEmpty()) {
            program = canberra;
            if (!soundFile.isEmpty()) {
                args = QStringList{QStringLiteral("--file=") + soundFile};
            } else {
                args = QStringList{QStringLiteral("-i"), QStringLiteral("bell")};
            }
        }
    }
    if (program.isEmpty() && !soundFile.isEmpty()) {
        if (const QString paPlay = QStandardPaths::findExecutable(QStringLiteral("paplay")); !paPlay.isEmpty()) {
            program = paPlay;
            args = QStringList{QStringLiteral("--"), soundFile};
        }
    }

    if (program.isEmpty()) {
        return false;
    }

    auto* const proc = new QProcess(this);
    m_player = proc;
    // Only the errors of the player go to the log of this program.
    proc->setProcessChannelMode(QProcess::ForwardedErrorChannel);
    proc->setStandardInputFile(QProcess::nullDevice());
    proc->setStandardOutputFile(QProcess::nullDevice());
    QObject::connect(proc, &QProcess::finished, this, [this, proc](int, QProcess::ExitStatus) {
        if (m_player.data() == proc) {
            m_player.clear();
        }
        proc->deleteLater();
    });
    QObject::connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError) {
        if (proc->state() == QProcess::NotRunning) {
            if (m_player.data() == proc) {
                m_player.clear();
            }
            proc->deleteLater();
        }
    });
    proc->start(program, args);
    return true;
}

} // namespace PhosphorShellApp
