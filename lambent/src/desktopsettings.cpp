// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "DesktopSettings.h"

#include <PhosphorPaths/SuiteDirectories.h>

#include <algorithm>
#include <utility>

namespace PhosphorShellApp {

using namespace DesktopSettingsTable;

namespace {

/// The place of a text in the choices. ConfigFile gives only texts that are there.
template<typename Value, typename Choices>
Value valueOf(const Choices& choices, const QJsonValue& value)
{
    return Value(std::ranges::find(choices, value.toString()) - choices.begin());
}

/// The text of a choice. QML can give any number for an enum, and one that is no choice has no text.
template<typename Choices, typename Value>
QJsonValue textOf(const Choices& choices, Value value)
{
    const auto index = std::size_t(value);
    return index < choices.size() ? QJsonValue(choices[index]) : QJsonValue();
}

} // namespace

DesktopSettings::DesktopSettings(QObject* parent)
    : DesktopSettings(PhosphorPaths::appConfigDir() + QStringLiteral("/desktop.json"), parent)
{
}

DesktopSettings::DesktopSettings(QString path, QObject* parent)
    : QObject(parent)
    , m_config(std::move(path), Rules)
{
    connect(&m_config, &ConfigFile::changed, this, &DesktopSettings::changed);
}

ConfigFile& DesktopSettings::config() noexcept
{
    return m_config;
}

bool DesktopSettings::isOn(QLatin1StringView path) const
{
    return m_config.value(path).toBool();
}

void DesktopSettings::save(QLatin1StringView path, const QJsonValue& value)
{
    if (value.isNull() || m_config.value(path) == value) {
        return;
    }
    if (const auto saved = m_config.save(path, value); !saved) {
        Q_EMIT notSaved(saved.error().reason);
    }
}

DesktopSettings::IconSize DesktopSettings::iconSize() const
{
    return valueOf<IconSize>(IconSizes, m_config.value(IconSizeKey));
}

void DesktopSettings::setIconSize(IconSize size)
{
    save(IconSizeKey, textOf(IconSizes, size));
}

DesktopSettings::SortKey DesktopSettings::sortKey() const
{
    return valueOf<SortKey>(SortKeys, m_config.value(SortBy));
}

void DesktopSettings::setSortKey(SortKey key)
{
    save(SortBy, textOf(SortKeys, key));
}

bool DesktopSettings::reverseOrder() const
{
    return isOn(ReverseOrder);
}

void DesktopSettings::setReverseOrder(bool on)
{
    save(ReverseOrder, on);
}

bool DesktopSettings::foldersFirst() const
{
    return isOn(FoldersFirst);
}

void DesktopSettings::setFoldersFirst(bool on)
{
    save(FoldersFirst, on);
}

bool DesktopSettings::arrangeAutomatically() const
{
    return isOn(ArrangeAutomatically);
}

void DesktopSettings::setArrangeAutomatically(bool on)
{
    save(ArrangeAutomatically, on);
}

bool DesktopSettings::alignToGrid() const
{
    return isOn(AlignToGrid);
}

void DesktopSettings::setAlignToGrid(bool on)
{
    save(AlignToGrid, on);
}

bool DesktopSettings::lockPlaces() const
{
    return isOn(LockPlaces);
}

void DesktopSettings::setLockPlaces(bool on)
{
    save(LockPlaces, on);
}

bool DesktopSettings::previews() const
{
    return isOn(Previews);
}

void DesktopSettings::setPreviews(bool on)
{
    save(Previews, on);
}

bool DesktopSettings::trashShown() const
{
    return isOn(ShowTrash);
}

void DesktopSettings::setTrashShown(bool on)
{
    save(ShowTrash, on);
}

bool DesktopSettings::iconsShown() const
{
    return isOn(ShowIcons);
}

void DesktopSettings::setIconsShown(bool on)
{
    save(ShowIcons, on);
}

} // namespace PhosphorShellApp
