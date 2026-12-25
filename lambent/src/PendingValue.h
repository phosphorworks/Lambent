// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QList>

#include <optional>

namespace PhosphorShellApp {

/// The values that were asked for and did not arrive yet, oldest first.
template<typename Value>
struct PendingValue
{
    struct Entry
    {
        Value value;
        quint64 ticket = 0;
    };
    QList<Entry> entries;
    /// The value of the service when it was last read.
    std::optional<Value> seen;

    [[nodiscard]] Value latest(const Value& current) const
    {
        return entries.isEmpty() ? current : entries.constLast().value;
    }
    /// A service tells no change for a value that it has, so there is then
    /// nothing to wait for. Returns whether @p value waits.
    bool add(const Value& value, const Value& current, quint64 ticket)
    {
        seen = current;
        if (!entries.isEmpty() && entries.constLast().value == value) {
            // One change answers both, and the time starts again.
            entries.last().ticket = ticket;
            return true;
        }
        if (entries.isEmpty() && current == value) {
            return false;
        }
        entries.append({value, ticket});
        return true;
    }
    /// An answer to one request also ends those before it. The later ones
    /// still wait. The service also tells changes of other values, and
    /// then @p value is no answer.
    void arrived(const Value& value)
    {
        if (seen == value) {
            return;
        }
        seen = value;
        for (qsizetype i = 0; i < entries.size(); ++i) {
            if (entries.at(i).value == value) {
                entries.remove(0, i + 1);
                return;
            }
        }
    }
    void remove(const Value& value)
    {
        entries.removeIf([&value](const Entry& entry) {
            return entry.value == value;
        });
    }
    /// Removes the request with @p ticket and the ones before it.
    void expire(quint64 ticket)
    {
        entries.removeIf([ticket](const Entry& entry) {
            return entry.ticket <= ticket;
        });
    }
};

} // namespace PhosphorShellApp
