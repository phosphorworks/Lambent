// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

// PhosphorI18n::tr() for the shell binary under the shell's own translation
// context. The shell ships untranslated until it gains a translation catalog
// of its own.

#pragma once

#include <QCoreApplication>
#include <QString>

class PhosphorI18n
{
    Q_DECLARE_TR_FUNCTIONS(phosphorshell)
};
