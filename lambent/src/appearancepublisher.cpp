// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "AppearancePublisher.h"

namespace PhosphorShellApp {

AppearancePublisher::AppearancePublisher(QObject* parent)
    : QObject(parent)
{
}

void AppearancePublisher::publish(const std::optional<AppearanceSnapshot>& snapshot)
{
    if (snapshot == m_snapshot) {
        return;
    }
    m_snapshot = snapshot;
    Q_EMIT changed();
}

void AppearancePublisher::withdraw()
{
    publish(std::nullopt);
}

} // namespace PhosphorShellApp
