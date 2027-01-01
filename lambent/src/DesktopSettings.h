// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "ConfigFile.h"
#include "SettingsTables.h"

#include <QJsonValue>
#include <QObject>
#include <QString>

namespace PhosphorShellApp {

/// How the desktop shows its icons: the settings of `~/.config/phosphor-works/lambent/desktop.json`.
///
/// It keeps no value of its own. A setter writes the file, and the value changes only when the file has it. So an edit
/// of the user by hand and a click in the menu take the same way.
class DesktopSettings final : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY_MOVE(DesktopSettings)
    Q_PROPERTY(IconSize iconSize READ iconSize WRITE setIconSize NOTIFY changed)
    Q_PROPERTY(SortKey sortKey READ sortKey WRITE setSortKey NOTIFY changed)
    Q_PROPERTY(bool reverseOrder READ reverseOrder WRITE setReverseOrder NOTIFY changed)
    Q_PROPERTY(bool foldersFirst READ foldersFirst WRITE setFoldersFirst NOTIFY changed)
    Q_PROPERTY(bool arrangeAutomatically READ arrangeAutomatically WRITE setArrangeAutomatically NOTIFY changed)
    Q_PROPERTY(bool alignToGrid READ alignToGrid WRITE setAlignToGrid NOTIFY changed)
    Q_PROPERTY(bool lockPlaces READ lockPlaces WRITE setLockPlaces NOTIFY changed)
    Q_PROPERTY(bool previews READ previews WRITE setPreviews NOTIFY changed)
    Q_PROPERTY(bool trashShown READ trashShown WRITE setTrashShown NOTIFY changed)
    Q_PROPERTY(bool iconsShown READ iconsShown WRITE setIconsShown NOTIFY changed)

public:
    /// In the order of DesktopSettingsTable::IconSizes.
    enum class IconSize {
        Small,
        Medium,
        Large
    };
    Q_ENUM(IconSize)
    /// In the order of DesktopSettingsTable::SortKeys.
    enum class SortKey {
        Name,
        Type,
        Size,
        Date
    };
    Q_ENUM(SortKey)

    explicit DesktopSettings(QObject* parent = nullptr);
    explicit DesktopSettings(QString path, QObject* parent = nullptr);

    /// The settings file. A change of it changes the desktop.
    [[nodiscard]] ConfigFile& config() noexcept;

    [[nodiscard]] IconSize iconSize() const;
    void setIconSize(IconSize size);
    [[nodiscard]] SortKey sortKey() const;
    void setSortKey(SortKey key);
    [[nodiscard]] bool reverseOrder() const;
    void setReverseOrder(bool on);
    [[nodiscard]] bool foldersFirst() const;
    void setFoldersFirst(bool on);
    [[nodiscard]] bool arrangeAutomatically() const;
    void setArrangeAutomatically(bool on);
    [[nodiscard]] bool alignToGrid() const;
    void setAlignToGrid(bool on);
    [[nodiscard]] bool lockPlaces() const;
    void setLockPlaces(bool on);
    [[nodiscard]] bool previews() const;
    void setPreviews(bool on);
    [[nodiscard]] bool trashShown() const;
    void setTrashShown(bool on);
    [[nodiscard]] bool iconsShown() const;
    void setIconsShown(bool on);

Q_SIGNALS:
    /// At least one value is another one.
    void changed();
    /// The file was not written, so nothing changed. `reason` is translated.
    void notSaved(const QString& reason);

private:
    [[nodiscard]] bool isOn(QLatin1StringView path) const;
    void save(QLatin1StringView path, const QJsonValue& value);

    ConfigFile m_config;
};

} // namespace PhosphorShellApp
