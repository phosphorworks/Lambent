// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <PhosphorLayer/defaults/DefaultScreenProvider.h>

#include <QString>

#include <functional>

namespace PhosphorShellApp {

/// The screens of Qt, with the focused one of the compositor. Qt does not know
/// it, so the default provider gives the primary screen in its place.
class FocusedScreenProvider final : public PhosphorLayer::DefaultScreenProvider
{
    Q_OBJECT
public:
    /// Gives the name of the focused output, or an empty text when it is not
    /// known.
    using OutputSource = std::move_only_function<QString() const>;

    explicit FocusedScreenProvider(QObject* parent = nullptr);
    ~FocusedScreenProvider() override;

    /// Everything that @p source reads must outlive the last call of focused().
    void setFocusedOutput(OutputSource source);

    /// Reads the source now, and keeps its name. Call it when the focus moves:
    /// an empty workspace has no focused window, and the focus is still on the
    /// last screen.
    void remember();

    /// The focused screen, or the last one that had the focus. Without both,
    /// the primary one.
    [[nodiscard]] QScreen* focused() const override;

private:
    OutputSource m_focusedOutput;
    QString m_lastOutput;
};

} // namespace PhosphorShellApp
