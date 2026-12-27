// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QDBusConnection>
#include <QDeadlineTimer>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <cstdint>
#include <expected>
#include <functional>
#include <optional>

namespace PhosphorServiceNetwork {
class NetworkHost;
}
namespace PhosphorServiceBluetooth {
class BluetoothHost;
class BluetoothAdapter;
}

namespace PhosphorShellApp {

/// Why a radio did not change.
enum class RadioError : std::uint8_t {
    /// The machine has no such radio, or its service does not run.
    Unavailable,
    /// A switch of the machine turns the radio off.
    HardwareBlocked,
    /// Another change waits for its answer.
    Busy,
    /// There is no earlier state to go back to.
    NothingToRestore,
    /// A service refused the change or did not confirm it, or another radio
    /// came on during airplane mode. Other radios can have changed.
    /// AirplaneController::error() has the text.
    Failed,
};
/// Called one time, when the radios have the new state or after an error. It can
/// be called before the request returns.
using RadioDone = std::move_only_function<void(std::expected<void, RadioError>)>;

// Coordinates the radios exposed by NetworkManager and BlueZ. It never
// disables global networking, so wired connections stay available.
class AirplaneController : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool available READ available NOTIFY changed)
    Q_PROPERTY(bool enabled READ enabled NOTIFY changed)
    Q_PROPERTY(bool pending READ pending NOTIFY changed)
    Q_PROPERTY(QString error READ error NOTIFY changed)
    Q_PROPERTY(bool wifiAvailable READ wifiAvailable NOTIFY changed)
    Q_PROPERTY(bool wifiEnabled READ wifiEnabled NOTIFY changed)
    Q_PROPERTY(bool wifiHardwareEnabled READ wifiHardwareEnabled NOTIFY changed)
    Q_PROPERTY(bool wwanAvailable READ wwanAvailable NOTIFY changed)
    Q_PROPERTY(bool wwanEnabled READ wwanEnabled NOTIFY changed)
    Q_PROPERTY(bool wwanHardwareEnabled READ wwanHardwareEnabled NOTIFY changed)
    Q_PROPERTY(bool bluetoothAvailable READ bluetoothAvailable NOTIFY changed)
    Q_PROPERTY(bool bluetoothEnabled READ bluetoothEnabled NOTIFY changed)
    Q_PROPERTY(bool restoreAvailable READ restoreAvailable NOTIFY changed)
public:
    explicit AirplaneController(QObject* parent = nullptr);
    explicit AirplaneController(QDBusConnection system, QObject* parent = nullptr);
    bool available() const;
    bool enabled() const
    {
        return m_enabled;
    }
    bool pending() const
    {
        return m_pending;
    }
    /// Why the last change failed. It names the way back only while restoreAvailable() is true, as its button.
    QString error() const;
    /// error() without the way back, for a place that has no button for it.
    const QString& plainError() const
    {
        return m_error;
    }
    /// Why the last change failed, as one short sentence for a message.
    const QString& failureReason() const
    {
        return m_failureReason;
    }
    bool wifiAvailable() const;
    bool wifiEnabled() const;
    bool wifiHardwareEnabled() const;
    bool wwanAvailable() const;
    bool wwanEnabled() const;
    bool wwanHardwareEnabled() const;
    bool bluetoothAvailable() const;
    bool bluetoothEnabled() const;
    bool restoreAvailable() const
    {
        return m_snapshot && !m_enabled && !m_pending;
    }
    /// The states from before airplane mode are there. restoreAvailable() is
    /// for the panel, which has the switch for this while airplane mode is on.
    [[nodiscard]] bool canRestore() const
    {
        return m_snapshot && !m_pending;
    }
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void setEnabled(bool enabled);
    Q_INVOKABLE void setWifiEnabled(bool enabled);
    Q_INVOKABLE void setWwanEnabled(bool enabled);
    Q_INVOKABLE void setBluetoothEnabled(bool enabled);
    /// The user turns the adapter at @p path on or off in the Bluetooth page, which writes it itself.
    Q_INVOKABLE void noteAdapterRequest(const QString& path, bool enabled);
    Q_INVOKABLE void restoreRadios();

    // The services, for a caller that shows or changes more than the radios.
    [[nodiscard]] PhosphorServiceNetwork::NetworkHost* network() const
    {
        return m_network;
    }
    [[nodiscard]] PhosphorServiceBluetooth::BluetoothHost* bluetooth() const
    {
        return m_bluetooth;
    }

    /// The time after which a change without a confirmation fails.
    static constexpr int kAnswerMs = 10000;
    /// The time after which one write has no answer.
    static constexpr int kCallMs = 8000;
    // The functions above for a caller that needs the end of the change.
    /// Another time than kAnswerMs, for a test.
    void setAnswerTime(int ms)
    {
        m_timeout.setInterval(ms);
    }
    /// Another time than kCallMs, for a test.
    void setCallTime(int ms)
    {
        m_callMs = ms;
    }
    /// How long a service can turn a new adapter on. For tests.
    void setLateTime(int ms)
    {
        m_lateMs = ms;
    }
    void requestAirplaneMode(bool enabled, RadioDone done);
    void requestWifi(bool enabled, RadioDone done);
    void requestWwan(bool enabled, RadioDone done);
    void requestBluetooth(bool enabled, RadioDone done);
    void requestRestore(RadioDone done);
Q_SIGNALS:
    void changed();

private:
    void publish();
    void radiosChanged();
    void watchAdapter(PhosphorServiceBluetooth::BluetoothAdapter* adapter);
    void begin(bool desiredMode, RadioDone done = {});
    void end(std::expected<void, RadioError> result);
    void write(const QString& key, bool value);
    void finishIfReady();
    void fail(const QString& message, const QString& reason);
    void clearSnapshot();
    /// Finds the radios that changed. When no change of the shell runs, someone wants the new state.
    /// Returns the adapters that their service turned on after they appeared.
    QStringList noteRadios(QStringList& unwanted);
    /// Notes the changes, and turns off what airplane mode wants off.
    void followRadios();
    /// Gives the adapters that were away at the end of airplane mode their states from before it.
    void settleOwed();
    /// The user or another program changed this radio after airplane mode failed, so its saved state is old.
    void forgetSaved(const QString& key);
    /// The way back leaves this adapter on.
    void keepOn(const QString& adapter);
    std::optional<RadioError> refusal(bool isAvailable, bool isHardwareOn) const;
    bool radioValue(const QString& key) const;
    /// Airplane mode is on or goes on, and Bluetooth is not allowed. It is false while the radios go back on.
    bool wantsBluetoothOff() const;
    /// The adapter at this path appeared off, and its service can still turn it on.
    bool isComingOn(const QString& path) const;
    QString adapterKey(PhosphorServiceBluetooth::BluetoothAdapter* adapter) const;
    /// The key of the adapter at this D-Bus path, or an empty text for another radio.
    QString adapterKeyAt(const QString& path) const;

    QDBusConnection m_bus;
    PhosphorServiceNetwork::NetworkHost* m_network;
    PhosphorServiceBluetooth::BluetoothHost* m_bluetooth;
    QTimer m_timeout;
    RadioDone m_done;
    QHash<QString, bool> m_targets;
    QHash<QString, bool> m_savedBluetooth;
    /// The adapters that appeared off during airplane mode, with no state from before. Their service can turn them on.
    QSet<QString> m_newBluetooth;
    /// The radios that are there, and whether each is on.
    QHash<QString, bool> m_radios;
    /// The writes that a service refused.
    QSet<QString> m_refused;
    /// The adapters that their service already turns on, so it did not do the write.
    QSet<QString> m_busy;
    /// A change of a radio that can still come.
    struct Late
    {
        bool value = false;
        /// The change of the shell that wrote it, or 0 for a service that turns an adapter on after it appears.
        quint64 generation = 0;
        QDeadlineTimer until = QDeadlineTimer(QDeadlineTimer::Forever);
        /// The user asked for it, so the way back leaves the radio alone after it. Nobody chose the other ones.
        bool isWanted = false;
        /// The last request of the user was Bluetooth off, so the shell turns the adapter off again until serviceUntil.
        bool isUnwanted = false;
        /// Until then, its service can turn the adapter on after it appeared. A refusal does not make it longer.
        QDeadlineTimer serviceUntil = QDeadlineTimer(0);
    };
    QHash<QString, Late> m_late;
    /// The late changes of the radios that the change that runs writes again.
    QHash<QString, Late> m_replaced;
    /// The saved states of the adapters that were away when airplane mode ended.
    QHash<QString, bool> m_owed;
    QByteArray m_published;
    QString m_error;
    QString m_failureReason;
    /// The sentence of error() about the way back, or empty.
    QString m_wayBack;
    quint64 m_generation = 0;
    int m_calls = 0;
    int m_callMs = kCallMs;
    int m_lateMs = kCallMs;
    bool m_batch = false;
    /// The change is airplane mode itself, not one radio.
    bool m_isModeRequest = false;
    bool m_pending = false;
    bool m_enabled = false;
    bool m_desiredMode = false;
    bool m_allowBluetooth = false;
    /// The value from before the change that runs.
    bool m_allowedBluetooth = false;
    bool m_snapshot = false;
    /// The network service was there at the last change.
    bool m_isNetworkKnown = false;
    std::optional<bool> m_savedWifi;
    std::optional<bool> m_savedWwan;
    bool m_restoring = false;
    /// The change that runs started during airplane mode.
    bool m_wasEnabled = false;
    /// The network service came during the change that runs.
    bool m_isNetworkLate = false;
    bool m_clearOnSuccess = false;
};
}
