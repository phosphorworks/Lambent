// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "filenotice.h"

#include <PhosphorFsLoader/SettingsFile.h>
#include <PhosphorFsLoader/SettingsFileWatcher.h>

#include <utility>

namespace Lambent::ControlModule {

using PhosphorFsLoader::SettingsFileWatcher;

FileNotice::FileNotice(const QString& path, std::function<bool()> isClean, QObject* parent)
    : Notice(parent)
    , m_isClean(std::move(isClean))
    , m_watcher(std::make_unique<SettingsFileWatcher>(path))
{
    setSeverity(Severity::Error);
    connect(m_watcher.get(), &SettingsFileWatcher::settingsRead, this, &FileNotice::clearIfClean);
    connect(m_watcher.get(), &SettingsFileWatcher::fileRemoved, this, &FileNotice::clearIfClean);
}

FileNotice::~FileNotice() = default;

void FileNotice::tell(const QString& message)
{
    // The text decides if the notice shows, so it comes last.
    setDetail(message);
    setText(PhosphorFsLoader::settingsFileMessageTitle());
}

void FileNotice::clearIfClean()
{
    if (m_isClean()) {
        setText(QString());
        setDetail(QString());
    }
}

} // namespace Lambent::ControlModule
