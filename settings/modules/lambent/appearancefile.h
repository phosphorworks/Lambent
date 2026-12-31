// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include "stagedfile.h"

#include <PhosphorTheme/AppearanceStore.h>

namespace Lambent::ControlModule {

class FileNotice;

/// appearance.json: the look of the shell, its bar, its dock and its lock screen.
///
/// A save writes the whole document, as each save of the shell does. AppearanceStore keeps a copy of a file whose wrong
/// values it replaces.
///
/// The changes are not a preview of AppearanceStore. Programs read a preview at once, and it stops Appearance in the
/// shell.
class AppearanceFile final : public StagedFile
{
    Q_OBJECT

public:
    explicit AppearanceFile(const QString& path, QObject* parent = nullptr);
    ~AppearanceFile() override;

    [[nodiscard]] PhosphorControl::Notice* notice() const override;

    /// The surface tint has an effect with the palette of the draft.
    [[nodiscard]] bool surfaceTintApplies() const;
    /// The user made a palette in the shell, so the palette "library" is there.
    [[nodiscard]] bool hasOwnPalette() const;

Q_SIGNALS:
    /// surfaceTintApplies() or hasOwnPalette() has another answer.
    void paletteStateChanged();

protected:
    [[nodiscard]] QVariantMap saved() const override;
    [[nodiscard]] QVariantMap draft() const override;
    bool edit(const Edit& values) override;
    void resetDraft() override;
    [[nodiscard]] std::expected<void, QString> write(const QStringList& edited) override;

private:
    bool editOne(const QString& key, const QVariant& value);
    void refreshPaletteState();

    PhosphorTheme::AppearanceStore m_store;
    PhosphorTheme::AppearanceStore m_draft;
    FileNotice* m_notice;
    bool m_surfaceTintApplies = false;
    bool m_hasOwnPalette = false;
};

} // namespace Lambent::ControlModule
