// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "AppearanceFeed.h"

#include "AppearancePublisher.h"

#include <PhosphorTheme/AppearanceStore.h>

#include <QGuiApplication>

#include <utility>

namespace PhosphorShellApp {

AppearanceFeed::AppearanceFeed(PhosphorTheme::AppearanceStore* store, AppearancePublisher* publisher,
                               FontInUse fontInUse, QObject* parent)
    : QObject(parent)
    , m_fontInUse(std::move(fontInUse))
    , m_store(store)
    , m_publisher(publisher)
{
    if (store && publisher) {
        // `roles` and `light` have rolesChanged as their signal. The settings,
        // `editing` and the saved state (Apply and Revert change only these)
        // have changed.
        connect(store, &PhosphorTheme::AppearanceStore::rolesChanged, this, [this] {
            readRoles();
            sync();
        });
        connect(store, &PhosphorTheme::AppearanceStore::changed, this, &AppearanceFeed::sync);
        // The program can add or remove the font that the user selected. Queued:
        // the first `fontInUse` registers the bundled fonts, which emits this
        // signal while the call still runs.
        if (m_fontInUse && qGuiApp) {
            connect(qGuiApp, &QGuiApplication::fontDatabaseChanged, this, &AppearanceFeed::sync, Qt::QueuedConnection);
        }
        readRoles();
        sync();
    }
}

void AppearanceFeed::readRoles()
{
    if (m_store) {
        m_roles = Appearance::colorRoles(m_store->roles());
        m_dark = !m_store->light();
    }
}

void AppearanceFeed::stop()
{
    if (m_store) {
        disconnect(m_store, nullptr, this, nullptr);
    }
    if (qGuiApp) {
        disconnect(qGuiApp, nullptr, this, nullptr);
    }
    if (m_publisher) {
        m_publisher->withdraw();
    }
    // A sync() that is queued already must not publish again.
    m_store = nullptr;
    m_publisher = nullptr;
}

void AppearanceFeed::sync()
{
    if (!m_store || !m_publisher) {
        return;
    }
    const QVariantMap values = m_store->values();
    AppearanceSource source;
    source.editing = m_store->editing();
    // Every key counts, also the ones that the app derives in the background
    // (a wallpaper palette from PaletteGenerator): a preview writes them only
    // to its draft. The store saves the ones for the saved wallpaper at the end
    // of the preview, and they are published then.
    source.dirty = !m_store->matchesSaved();
    source.dark = m_dark;
    source.followsSystem = values.value(QStringLiteral("followSystemColorScheme")).toBool();
    const QVariant rawContrast = values.value(QStringLiteral("highContrast"));
    if (rawContrast.metaType().id() == QMetaType::Bool) {
        source.highContrast = rawContrast.toBool();
    } else {
        const QVariant altContrast = values.value(QStringLiteral("contrast"));
        source.highContrast = (altContrast.metaType().id() == QMetaType::UInt && altContrast.toUInt() == 1u)
            || (altContrast.metaType().id() == QMetaType::Int && altContrast.toInt() == 1)
            || (altContrast.metaType().id() == QMetaType::Bool && altContrast.toBool())
            || (altContrast.metaType().id() == QMetaType::QString && altContrast.toString() == QLatin1String("high"));
    }
    source.reducedMotion = !values.value(QStringLiteral("motion"), true).toBool();
    source.focusStop = values.value(QStringLiteral("focusStop"), -1).toInt();
    source.uiFont = values.value(QStringLiteral("uiFont")).toString();
    if (m_fontInUse) {
        source.uiFont = m_fontInUse(source.uiFont);
    }
    source.textScale = values.value(QStringLiteral("textScale"), source.textScale).toInt();
    source.cornerRadius = values.value(QStringLiteral("radius"), source.cornerRadius).toInt();
    source.density = values.value(QStringLiteral("density"), source.density).toString();
    source.roles = m_roles;
    m_publisher->publish(Appearance::nextSnapshot(m_publisher->snapshot(), source));
}

} // namespace PhosphorShellApp
