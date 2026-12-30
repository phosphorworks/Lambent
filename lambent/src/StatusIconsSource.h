// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QCollator>
#include <QHash>
#include <QLocale>
#include <QObject>
#include <QStringList>
#include <QVariantList>

#include <algorithm>

namespace PhosphorServicePipeWire {
class PipeWireHost;
}

namespace PhosphorShellApp {
class QuickSettingsController;
class AirplaneController;
class KeepAwakeController;
class NotificationController;
class TileSwitches;

struct StatusIconState
{
    QString summary;
    QString iconName;
    QString error;
    bool available = false;
    bool active = false;
    bool off = false;
    bool attention = false;
    bool pending = false;
    int percent = -1;
    bool operator==(const StatusIconState&) const = default;
};

struct StatusIconsSnapshot
{
    QHash<QString, StatusIconState> states;
    QVariantList outputs;
    QString powerProfile;
    QStringList powerProfiles;
    int volume = 0;
    bool muted = false;
    bool audioAvailable = false;
    bool operator==(const StatusIconsSnapshot&) const = default;
};

/// Sorts sound outputs by their name, as a person expects: 2 comes before 10, and a letter with an accent is beside the
/// plain one. The C locale compares the codes of the letters, so it gets the English order.
inline void sortOutputs(QVariantList& outputs)
{
    const QLocale locale = QLocale().collation();
    QCollator collator(locale.language() == QLocale::C ? QLocale(QLocale::English) : locale);
    collator.setNumericMode(true);
    const auto text = [](const QVariant& output, QLatin1StringView key) {
        return output.toMap().value(key).toString();
    };
    std::ranges::sort(outputs, [&](const QVariant& a, const QVariant& b) {
        const int order = collator.compare(text(a, QLatin1StringView("name")), text(b, QLatin1StringView("name")));
        return order != 0 ? order < 0 : text(a, QLatin1StringView("id")) < text(b, QLatin1StringView("id"));
    });
}

// Read snapshots and explicit actions form the boundary between indicator
// preferences and system services. Tests inject a source without connecting
// to the host's D-Bus or PipeWire services.
class StatusIconsSource : public QObject
{
    Q_OBJECT
public:
    using QObject::QObject;
    virtual StatusIconsSnapshot snapshot() const = 0;
    virtual bool toggle(const QString& id) = 0;
    virtual bool setVolume(int percent) = 0;
    virtual bool selectOutput(const QString& id) = 0;
    virtual bool setPowerProfile(const QString& id) = 0;
    virtual void setAudioHost(PhosphorServicePipeWire::PipeWireHost* host) = 0;
Q_SIGNALS:
    void changed();
};

StatusIconsSource* createStatusIconsSource(QuickSettingsController* quickSettings, AirplaneController* airplane,
                                           NotificationController* notifications, KeepAwakeController* keepAwake,
                                           TileSwitches* switches, QObject* parent);
}
