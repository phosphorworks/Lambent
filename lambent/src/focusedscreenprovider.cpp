// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "FocusedScreenProvider.h"

#include <QScreen>

#include <algorithm>
#include <utility>

namespace PhosphorShellApp {

FocusedScreenProvider::FocusedScreenProvider(QObject* parent)
    : DefaultScreenProvider(parent)
{
}

FocusedScreenProvider::~FocusedScreenProvider() = default;

void FocusedScreenProvider::setFocusedOutput(OutputSource source)
{
    m_focusedOutput = std::move(source);
}

void FocusedScreenProvider::remember()
{
    if (QString output = m_focusedOutput ? m_focusedOutput() : QString(); !output.isEmpty()) {
        m_lastOutput = std::move(output);
    }
}

QScreen* FocusedScreenProvider::focused() const
{
    QString output = m_focusedOutput ? m_focusedOutput() : QString();
    if (output.isEmpty()) {
        output = m_lastOutput;
    }
    if (!output.isEmpty()) {
        const QList<QScreen*> all = screens();
        const auto found = std::ranges::find(all, output, &QScreen::name);
        if (found != all.cend()) {
            return *found;
        }
    }
    return primary();
}

} // namespace PhosphorShellApp
