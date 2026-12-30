// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "stagedfile.h"

#include <algorithm>
#include <utility>

namespace Lambent::ControlModule {

StagedFile::StagedFile(QObject* parent)
    : QObject(parent)
{
}

StagedFile::~StagedFile() = default;

void StagedFile::init(QList<PhosphorConfig::KeyDef> keys)
{
    for (PhosphorConfig::KeyDef& key : keys) {
        const QString name = key.key;
        m_keys.insert(name, std::move(key));
    }
    m_base = saved();
    resetDraft();
    m_shown = draft();
}

const PhosphorConfig::KeyDef* StagedFile::keyDef(const QString& key) const
{
    const auto it = m_keys.constFind(key);
    return it == m_keys.cend() ? nullptr : &*it;
}

QStringList StagedFile::keys() const
{
    return m_keys.keys();
}

QVariant StagedFile::value(const QString& key) const
{
    return m_shown.value(key);
}

bool StagedFile::isModified(const QString& key) const
{
    return m_shown.value(key) != m_base.value(key);
}

void StagedFile::announce()
{
    const QVariantMap before = std::exchange(m_shown, draft());
    for (const QString& key : keys()) {
        if (m_shown.value(key) != before.value(key)) {
            Q_EMIT valueChanged(key);
        }
    }
}

void StagedFile::editAndNote(const QString& key, const QVariant& value)
{
    const QVariantMap before = draft();
    if (!m_keys.contains(key) || !edit(key, value) || draft() == before) {
        return;
    }
    if (!m_edits.isEmpty() && m_edits.constLast().key == key) {
        // A slider gives many values for one edit. What the one before did to other values goes with it.
        m_edits.last().value = value;
        rebuildDraft();
    } else {
        m_edits.append({key, value});
        forgetEditsWhenClean();
    }
}

void StagedFile::rebuildDraft()
{
    resetDraft();
    QList<Edit> refused;
    m_edits.removeIf([this, &refused](const Edit& entry) {
        if (edit(entry.key, entry.value)) {
            return false;
        }
        refused.append(entry);
        return true;
    });
    // One can fit after a later one.
    for (const Edit& entry : std::as_const(refused)) {
        if (edit(entry.key, entry.value)) {
            m_edits.append(entry);
        }
    }
    forgetEditsWhenClean();
}

void StagedFile::forgetEditsWhenClean()
{
    if (!m_edits.isEmpty() && draft() == m_base) {
        m_edits.clear();
        resetDraft();
    }
}

void StagedFile::setValue(const QString& key, const QVariant& value)
{
    editAndNote(key, value);
    announce();
}

void StagedFile::discard(const QStringList& keys)
{
    m_edits.removeIf([&keys](const Edit& entry) {
        return keys.contains(entry.key);
    });
    rebuildDraft();
    announce();
}

void StagedFile::reset(const QStringList& keys)
{
    for (const QString& key : keys) {
        if (const PhosphorConfig::KeyDef* const def = keyDef(key)) {
            editAndNote(key, def->defaultValue);
        }
    }
    announce();
}

std::expected<void, QString> StagedFile::save()
{
    if (!m_edits.isEmpty()) {
        QStringList edited;
        for (const Edit& entry : std::as_const(m_edits)) {
            edited.append(entry.key);
        }
        if (auto written = write(edited); !written) {
            return written;
        }
    }
    m_edits.clear();
    m_base = saved();
    resetDraft();
    announce();
    Q_EMIT baselineChanged();
    return {};
}

void StagedFile::takeSaved()
{
    // Also with the same values: an entry in the file can be new, and other values depend on it.
    const QVariantMap before = std::exchange(m_base, saved());
    rebuildDraft();
    announce();
    if (m_base != before) {
        Q_EMIT baselineChanged();
    }
}

} // namespace Lambent::ControlModule
