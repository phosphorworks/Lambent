// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "OsdController.h"

#include <QDebug>
#include <QMetaObject>
#include <QVariant>

#include <algorithm>
#include <iterator>
#include <utility>

namespace PhosphorShellApp {

const QStringList& OsdController::kinds()
{
    static const QStringList kinds{
        QStringLiteral("volume"), QStringLiteral("brightness"), QStringLiteral("keyboard"),
        QStringLiteral("mic"),    QStringLiteral("micLevel"),   QStringLiteral("caps"),
    };
    return kinds;
}

OsdController::OsdController(QObject* parent)
    : QObject(parent)
{
}

OsdController::~OsdController() = default;

void OsdController::attachHost(QObject* host)
{
    if (!host) {
        return;
    }
    for (const auto& existing : m_hosts) {
        if (existing == host) {
            return;
        }
    }
    m_hosts.append(QPointer<QObject>(host));
}

void OsdController::detachHost(QObject* host)
{
    m_hosts.removeIf([host](const QPointer<QObject>& entry) {
        return entry.isNull() || entry == host;
    });
}

int OsdController::hostCount() const
{
    int count = 0;
    for (const auto& host : m_hosts) {
        if (!host.isNull()) {
            ++count;
        }
    }
    return count;
}

template<typename... Arguments>
bool OsdController::ask(const char* function, const Arguments&... arguments)
{
    // Sweep dead hosts first so a reload never leaves a null in the list.
    m_hosts.removeIf([](const QPointer<QObject>& entry) {
        return entry.isNull();
    });
    if (m_hosts.isEmpty()) {
        qWarning() << "OsdController: no OSD host attached; cannot call" << function;
    }
    bool accepted = false;
    for (const auto& host : std::as_const(m_hosts)) {
        // The function of a host is QML, so it is invoked by name with
        // QVariant parameters, which is how the engine exposes it.
        QVariant result;
        if (!QMetaObject::invokeMethod(host.data(), function, Qt::DirectConnection, qReturnArg(result),
                                       QVariant(arguments)...)) {
            qWarning() << "OsdController: attached host has no matching" << function;
            continue;
        }
        accepted = result.toBool() || accepted;
    }
    return accepted;
}

bool OsdController::show(const QString& kind, int value, bool muted, const QString& targetScreen)
{
    if (!kinds().contains(kind)) {
        qWarning() << "OsdController: unknown OSD kind" << kind;
        return false;
    }

    // The panel shows a volume of 0 as muted.
    if (muted
        && (kind == QLatin1String("volume") || kind == QLatin1String("mic") || kind == QLatin1String("micLevel"))) {
        value = 0;
    }
    // The stateful OSDs read the value as a toggle, the value-based ones
    // get `undefined` for active, which an invalid QVariant becomes on the
    // QML side.
    const bool stateful = kind == QLatin1String("mic") || kind == QLatin1String("caps");
    const QVariant active = stateful ? QVariant(value != 0) : QVariant();
    return ask("show", kind, value, active, targetScreen);
}

bool OsdController::showText(const QString& icon, const QString& text, const QString& targetScreen)
{
    return ask("showText", icon, text, targetScreen);
}

void OsdController::expect(const QString& kind, int value)
{
    m_expected.append({kind, value, QDeadlineTimer(kAnswerMs)});
}

bool OsdController::takeExpected(const QString& kind, int value)
{
    m_expected.removeIf([](const Expected& entry) {
        return entry.until.hasExpired();
    });
    const auto found = std::ranges::find_if(m_expected, [&](const Expected& entry) {
        return entry.kind == kind && entry.value == value;
    });
    if (found == m_expected.end()) {
        return m_reading;
    }
    const auto answered = std::distance(m_expected.begin(), found);
    for (auto i = answered; i >= 0; --i) {
        if (m_expected.at(i).kind == kind) {
            m_expected.removeAt(i);
        }
    }
    return true;
}

void OsdController::setReading(bool reading)
{
    m_reading = reading;
}

void OsdController::forgetExpected(const QString& kind)
{
    m_expected.removeIf([&kind](const Expected& entry) {
        return entry.kind == kind;
    });
}

} // namespace PhosphorShellApp
