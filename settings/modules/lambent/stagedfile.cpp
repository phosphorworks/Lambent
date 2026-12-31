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

void StagedFile::editAndNote(const Edit& values)
{
    const QVariantMap before = draft();
    if (!edit(values) || draft() == before) {
        return;
    }
    if (!m_edits.isEmpty() && std::ranges::equal(m_edits.constLast(), values, {}, &Value::key, &Value::key)) {
        // A slider gives many values for one edit. What the one before did to other values goes with it.
        m_edits.last() = values;
        rebuildDraft();
    } else {
        m_edits.append(values);
        forgetEditsWhenClean();
    }
}

void StagedFile::rebuildDraft()
{
    resetDraft();
    QList<Edit> refused;
    m_edits.removeIf([this, &refused](const Edit& entry) {
        if (edit(entry)) {
            return false;
        }
        refused.append(entry);
        return true;
    });
    // One can fit after a later one.
    for (const Edit& entry : std::as_const(refused)) {
        if (edit(entry)) {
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
    if (m_keys.contains(key)) {
        editAndNote({{key, value}});
    }
    announce();
}

void StagedFile::discard(const QStringList& keys)
{
    for (Edit& entry : m_edits) {
        entry.removeIf([&keys](const Value& value) {
            return keys.contains(value.key);
        });
    }
    m_edits.removeIf([](const Edit& entry) {
        return entry.isEmpty();
    });
    rebuildDraft();
    announce();
}

void StagedFile::reset(const QStringList& keys)
{
    Edit defaults;
    for (const QString& key : keys) {
        if (const PhosphorConfig::KeyDef* const def = keyDef(key)) {
            defaults.append({key, def->defaultValue});
            editAndNote({defaults.constLast()});
        }
    }
    // The file refuses a default that another key still has. Two times can each have the default of the other one, so
    // the rest goes together.
    const QVariantMap values = draft();
    defaults.removeIf([&values](const Value& entry) {
        return values.value(entry.key) == entry.value;
    });
    if (!defaults.isEmpty()) {
        editAndNote(defaults);
    }
    announce();
}

std::expected<void, QString> StagedFile::save()
{
    if (!m_edits.isEmpty()) {
        QStringList edited;
        for (const Edit& entry : std::as_const(m_edits)) {
            for (const Value& value : entry) {
                edited.append(value.key);
            }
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
