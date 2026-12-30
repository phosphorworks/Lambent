// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <PhosphorControl/Notice.h>

#include <functional>
#include <memory>

namespace PhosphorFsLoader {
class SettingsFileWatcher;
}

namespace Lambent::ControlModule {

/// The message about a mistake in one settings file. It shows until the user corrects the file.
class FileNotice final : public PhosphorControl::Notice
{
    Q_OBJECT

public:
    /// @p isClean tells if the file at @p path has no mistake now.
    FileNotice(const QString& path, std::function<bool()> isClean, QObject* parent = nullptr);
    ~FileNotice() override;

    /// Shows @p message, a sentence with the name of the file and the reason.
    void tell(const QString& message);

private:
    void clearIfClean();

    std::function<bool()> m_isClean;
    std::unique_ptr<PhosphorFsLoader::SettingsFileWatcher> m_watcher;
};

} // namespace Lambent::ControlModule
