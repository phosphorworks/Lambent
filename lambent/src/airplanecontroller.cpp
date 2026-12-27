// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#include "AirplaneController.h"
#include "PhosphorShellI18n.h"

#include <PhosphorServiceBluetooth/BluetoothAdapter.h>
#include <PhosphorServiceBluetooth/BluetoothHost.h>
#include <PhosphorServiceNetwork/NetworkDevice.h>
#include <PhosphorServiceNetwork/NetworkHost.h>

#include <QDBusError>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QDBusVariant>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLoggingCategory>

#include <algorithm>
#include <utility>

Q_LOGGING_CATEGORY(lcAirplane, "phosphorshell.airplane")

namespace PhosphorShellApp {
namespace {
const QString networkService = QStringLiteral("org.freedesktop.NetworkManager");
const QString networkPath = QStringLiteral("/org/freedesktop/NetworkManager");
const QString bluetoothService = QStringLiteral("org.bluez");
const QString bluetoothInterface = QStringLiteral("org.bluez.Adapter1");
const QString radioPropertiesInterface = QStringLiteral("org.freedesktop.DBus.Properties");
const QString wifiKey = QStringLiteral("wifi");
const QString wwanKey = QStringLiteral("wwan");

bool isUnanswered(const QDBusError& error)
{
    return error.type() == QDBusError::NoReply || error.type() == QDBusError::TimedOut
        || error.type() == QDBusError::Timeout;
}

/// BlueZ refuses a write while it turns the adapter on itself.
bool isBusy(const QDBusError& error)
{
    return error.name() == QLatin1String("org.bluez.Error.Busy");
}

/// A bus error as one short sentence for the user.
QString reasonOf(const QDBusError& error)
{
    if (isUnanswered(error))
        return PhosphorI18n::tr("The radios did not answer.");
    switch (error.type()) {
    case QDBusError::ServiceUnknown:
    case QDBusError::NoServer:
    case QDBusError::Disconnected:
        return PhosphorI18n::tr("The radio service is not available.");
    default:
        return PhosphorI18n::tr("The system refused it.");
    }
}

/// The error of requestRestore() while the network service is away.
QString networkMissing()
{
    return PhosphorI18n::tr("The network service is not available.");
}

/// The error of a write for the user. A radio that can still change did not fail for certain.
QString writeError(const QHash<QString, bool>& targets, const QString& key, bool canStillChange)
{
    if (targets.size() > 1) {
        // The services can give different answers.
        return targets.contains(wifiKey) || targets.contains(wwanKey)
            ? PhosphorI18n::tr("Some radios did not confirm the change. Check their states.")
            : PhosphorI18n::tr("Some Bluetooth adapters did not confirm the change. Check their states.");
    }
    if (key == wifiKey)
        return canStillChange ? PhosphorI18n::tr("Wi-Fi did not confirm the change. Check its state.")
                              : PhosphorI18n::tr("Wi-Fi did not change.");
    if (key == wwanKey)
        return canStillChange ? PhosphorI18n::tr("Mobile broadband did not confirm the change. Check its state.")
                              : PhosphorI18n::tr("Mobile broadband did not change.");
    return canStillChange ? PhosphorI18n::tr("Bluetooth did not confirm the change. Check its state.")
                          : PhosphorI18n::tr("Bluetooth did not change.");
}

// A request that no caller waits for has no function.
void answer(RadioDone& done, std::expected<void, RadioError> result)
{
    if (done)
        done(result);
}
}

AirplaneController::AirplaneController(QObject* parent)
    : AirplaneController(QDBusConnection::systemBus(), parent)
{
}

AirplaneController::AirplaneController(QDBusConnection system, QObject* parent)
    : QObject(parent)
    , m_bus(std::move(system))
    , m_network(new PhosphorServiceNetwork::NetworkHost(m_bus, this))
    , m_bluetooth(new PhosphorServiceBluetooth::BluetoothHost(m_bus, bluetoothService, this))
{
    using Network = PhosphorServiceNetwork::NetworkHost;
    for (auto signal : {&Network::availableChanged, &Network::wirelessEnabledChanged,
                        &Network::wirelessHardwareEnabledChanged, &Network::wwanChanged, &Network::deviceCountChanged})
        connect(m_network, signal, this, &AirplaneController::radiosChanged);
    connect(m_network, &Network::deviceAdded, this, [this](PhosphorServiceNetwork::NetworkDevice* device) {
        connect(device, &PhosphorServiceNetwork::NetworkDevice::deviceTypeChanged, this, &AirplaneController::publish);
        publish();
    });
    connect(m_bluetooth, &PhosphorServiceBluetooth::BluetoothHost::adapterAdded, this,
            &AirplaneController::watchAdapter);
    connect(m_bluetooth, &PhosphorServiceBluetooth::BluetoothHost::adapterRemoved, this,
            [this](PhosphorServiceBluetooth::BluetoothAdapter* adapter) {
                if (m_targets.contains(adapter->dbusPath()))
                    fail(PhosphorI18n::tr("A Bluetooth adapter was disconnected before its radio change completed."),
                         PhosphorI18n::tr("A Bluetooth adapter was disconnected."));
                radiosChanged();
            });
    auto* watcher = new QDBusServiceWatcher(this);
    watcher->setConnection(m_bus);
    watcher->setWatchMode(QDBusServiceWatcher::WatchForOwnerChange);
    watcher->addWatchedService(networkService);
    watcher->addWatchedService(bluetoothService);
    connect(watcher, &QDBusServiceWatcher::serviceOwnerChanged, this,
            [this](const QString&, const QString& oldOwner, const QString& newOwner) {
                if (!oldOwner.isEmpty() && (m_pending || m_enabled)) {
                    m_enabled = false;
                    fail(PhosphorI18n::tr(
                             "A radio service restarted. Check the radio states before enabling airplane mode again."),
                         newOwner.isEmpty() ? PhosphorI18n::tr("The radio service stopped.")
                                            : PhosphorI18n::tr("The radio service restarted."));
                }
            });
    m_timeout.setSingleShot(true);
    m_timeout.setInterval(kAnswerMs);
    connect(&m_timeout, &QTimer::timeout, this, [this] {
        fail(PhosphorI18n::tr("The radio change was not confirmed. Check the radio states and try again."),
             PhosphorI18n::tr("The radios did not answer."));
    });
    publish();
}

bool AirplaneController::available() const
{
    return m_network->available() || bluetoothAvailable();
}
bool AirplaneController::wifiAvailable() const
{
    if (!m_network->available())
        return false;
    for (auto* device : m_network->devices()) {
        if (device->deviceType() == PhosphorServiceNetwork::NetworkDevice::Wifi)
            return true;
    }
    return false;
}
bool AirplaneController::wifiEnabled() const
{
    return m_network->available() && m_network->wirelessEnabled();
}
bool AirplaneController::wifiHardwareEnabled() const
{
    return m_network->available() && m_network->wirelessHardwareEnabled();
}
bool AirplaneController::wwanAvailable() const
{
    if (!m_network->available() || !m_network->wwanSupported())
        return false;
    for (auto* device : m_network->devices()) {
        if (device->deviceType() == PhosphorServiceNetwork::NetworkDevice::Modem)
            return true;
    }
    return false;
}
bool AirplaneController::wwanEnabled() const
{
    return m_network->available() && m_network->wwanEnabled();
}
bool AirplaneController::wwanHardwareEnabled() const
{
    return m_network->available() && m_network->wwanHardwareEnabled();
}
bool AirplaneController::bluetoothAvailable() const
{
    return m_bluetooth->adapterCount() > 0;
}
bool AirplaneController::bluetoothEnabled() const
{
    for (auto* adapter : m_bluetooth->adapters()) {
        if (adapter->powered())
            return true;
    }
    return false;
}

QString AirplaneController::error() const
{
    return m_wayBack.isEmpty() || !restoreAvailable() ? m_error : m_error + QLatin1Char(' ') + m_wayBack;
}

void AirplaneController::publish()
{
    const auto value =
        QJsonDocument(QJsonArray{available(), enabled(), pending(), error(), m_error, wifiAvailable(), wifiEnabled(),
                                 wifiHardwareEnabled(), wwanAvailable(), wwanEnabled(), wwanHardwareEnabled(),
                                 bluetoothAvailable(), bluetoothEnabled(), restoreAvailable()})
            .toJson(QJsonDocument::Compact);
    if (value == m_published)
        return;
    m_published = value;
    Q_EMIT changed();
}

void AirplaneController::clearSnapshot()
{
    m_snapshot = false;
    m_savedWifi.reset();
    m_savedWwan.reset();
    m_savedBluetooth.clear();
    m_newBluetooth.clear();
}

void AirplaneController::forgetSaved(const QString& key)
{
    if (key == wifiKey)
        m_savedWifi.reset();
    else if (key == wwanKey)
        m_savedWwan.reset();
    for (auto* adapter : m_bluetooth->adapters()) {
        if (adapter->dbusPath() == key) {
            m_savedBluetooth.remove(adapterKey(adapter));
            m_newBluetooth.remove(adapterKey(adapter));
        }
    }
    m_snapshot = m_savedWifi || m_savedWwan || !m_savedBluetooth.isEmpty();
}

void AirplaneController::keepOn(const QString& adapter)
{
    if (m_savedBluetooth.contains(adapter))
        m_savedBluetooth.insert(adapter, true);
    m_newBluetooth.remove(adapter);
}

QStringList AirplaneController::noteRadios(QStringList& unwanted)
{
    QHash<QString, bool> now;
    if (m_network->available()) {
        now.insert(wifiKey, wifiEnabled());
        now.insert(wwanKey, wwanEnabled());
    }
    for (auto* adapter : m_bluetooth->adapters())
        now.insert(adapter->dbusPath(), adapter->powered());
    const auto before = std::exchange(m_radios, now);
    // A radio that goes away follows no change any more.
    m_late.removeIf([&now](const auto& late) {
        return !now.contains(late.key());
    });
    const bool canForget = m_snapshot && !m_enabled && !m_pending;
    QStringList turnedOn;
    for (auto it = now.cbegin(); it != now.cend(); ++it) {
        const QString adapter = adapterKeyAt(it.key());
        const auto old = before.constFind(it.key());
        if (old == before.cend()) {
            // A radio that comes with its service is no choice of the user. BlueZ can turn an adapter on after it
            // appears.
            if (!adapter.isEmpty() && !*it && (m_snapshot || m_owed.contains(adapter)))
                m_late.insert(
                    it.key(),
                    {.value = true, .until = QDeadlineTimer(m_lateMs), .serviceUntil = QDeadlineTimer(m_lateMs)});
            continue;
        }
        if (*old == *it)
            continue;
        const bool isRepeated = *it && m_replaced.take(it.key()).isWanted;
        m_replaced.remove(it.key());
        const auto late = m_late.constFind(it.key());
        const bool isAwaited = late != m_late.cend() && late->value == *it && !late->until.hasExpired();
        const bool isWanted = isRepeated || (isAwaited && late->isWanted);
        const bool isLate = isAwaited && !isWanted;
        if (isLate && late->generation == 0)
            (late->isUnwanted && !late->serviceUntil.hasExpired() ? unwanted : turnedOn).append(it.key());
        m_late.remove(it.key());
        // The change that runs can still need the saved states. An adapter with a state from before airplane mode keeps
        // it, unless its service refused the user.
        if (isWanted && m_pending && (m_newBluetooth.contains(adapter) || m_refused.contains(it.key())))
            keepOn(adapter);
        if (isLate || m_pending)
            continue;
        m_owed.remove(adapter);
        if (canForget)
            forgetSaved(it.key());
    }
    return turnedOn;
}

void AirplaneController::followRadios()
{
    QStringList unwanted;
    QStringList turnedOn = noteRadios(unwanted);
    for (const QString& path : turnedOn) {
        // Without airplane mode, this new adapter would be on.
        const QString key = adapterKeyAt(path);
        if (m_newBluetooth.remove(key) && m_savedBluetooth.contains(key))
            m_savedBluetooth.insert(key, true);
    }
    // Also a single change or the way back can want this adapter off.
    if (!wantsBluetoothOff()) {
        turnedOn.removeIf([this](const QString& path) {
            return !m_pending || m_targets.value(path, true);
        });
    }
    turnedOn += unwanted;
    if (turnedOn.isEmpty())
        return;
    if (!m_pending)
        begin(m_enabled);
    for (const QString& key : turnedOn)
        write(key, false);
    m_batch = false;
}

void AirplaneController::settleOwed()
{
    if (m_pending || m_enabled || m_owed.isEmpty())
        return;
    QHash<QString, bool> changes;
    for (auto* adapter : m_bluetooth->adapters()) {
        const auto owed = m_owed.constFind(adapterKey(adapter));
        if (owed == m_owed.cend())
            continue;
        if (adapter->powered() != *owed)
            changes.insert(adapter->dbusPath(), *owed);
        else if (*owed || !m_late.contains(adapter->dbusPath()))
            m_owed.erase(owed);
    }
    if (changes.isEmpty())
        return;
    begin(false);
    for (auto it = changes.cbegin(); it != changes.cend(); ++it)
        write(it.key(), *it);
    m_batch = false;
    finishIfReady();
}

QString AirplaneController::adapterKeyAt(const QString& path) const
{
    for (auto* adapter : m_bluetooth->adapters()) {
        if (adapter->dbusPath() == path)
            return adapterKey(adapter);
    }
    return {};
}

void AirplaneController::radiosChanged()
{
    followRadios();
    const bool isNetworkNew = !std::exchange(m_isNetworkKnown, m_network->available());
    if (m_pending && isNetworkNew && m_isNetworkKnown)
        m_isNetworkLate = true;
    if (!m_pending && m_isNetworkKnown && m_error == networkMissing()) {
        m_error.clear();
        m_wayBack.clear();
        m_failureReason.clear();
    }
    if (!m_pending && m_enabled && (wifiEnabled() || wwanEnabled() || (!m_allowBluetooth && bluetoothEnabled()))) {
        // Respect another client's explicit radio change. Do not restore other
        // radios or immediately fight the new value by writing it back.
        m_enabled = false;
        // A service that starts with its radio on is no such change, so the way back stays.
        if (!isNetworkNew || (!m_allowBluetooth && bluetoothEnabled()))
            clearSnapshot();
    }
    finishIfReady();
    settleOwed();
    publish();
}

QString AirplaneController::adapterKey(PhosphorServiceBluetooth::BluetoothAdapter* adapter) const
{
    return adapter->address().isEmpty() ? adapter->dbusPath() : adapter->address();
}

void AirplaneController::watchAdapter(PhosphorServiceBluetooth::BluetoothAdapter* adapter)
{
    connect(adapter, &PhosphorServiceBluetooth::BluetoothAdapter::poweredChanged, this,
            &AirplaneController::radiosChanged);
    followRadios();
    if (wantsBluetoothOff()) {
        const auto key = adapterKey(adapter);
        if (!m_savedBluetooth.contains(key)) {
            m_savedBluetooth.insert(key, m_owed.value(key, adapter->powered()));
            if (!adapter->powered() && !m_owed.contains(key))
                m_newBluetooth.insert(key);
        }
        m_owed.remove(key);
        if (!m_pending)
            begin(true);
        write(adapter->dbusPath(), false);
        m_batch = false;
        finishIfReady();
    }
    settleOwed();
    publish();
}

void AirplaneController::refresh()
{
    m_network->refresh();
    m_bluetooth->refresh();
}

void AirplaneController::begin(bool desiredMode, RadioDone done)
{
    m_done = std::move(done);
    ++m_generation;
    m_pending = true;
    m_batch = true;
    m_desiredMode = desiredMode;
    m_calls = 0;
    m_targets.clear();
    m_error.clear();
    m_wayBack.clear();
    m_refused.clear();
    m_busy.clear();
    m_replaced.clear();
    m_wasEnabled = m_enabled;
    m_isModeRequest = false;
    m_isNetworkLate = false;
    m_clearOnSuccess = false;
    m_allowedBluetooth = m_allowBluetooth;
    m_timeout.start();
}

void AirplaneController::end(std::expected<void, RadioError> result)
{
    // Taken first: a slot on changed() or the caller can start the next change.
    auto done = std::exchange(m_done, {});
    publish();
    if (done)
        done(result);
    settleOwed();
}

bool AirplaneController::radioValue(const QString& key) const
{
    if (key == wifiKey)
        return wifiEnabled();
    if (key == wwanKey)
        return wwanEnabled();
    for (auto* adapter : m_bluetooth->adapters()) {
        if (adapter->dbusPath() == key)
            return adapter->powered();
    }
    return false;
}

bool AirplaneController::wantsBluetoothOff() const
{
    return !m_allowBluetooth && (m_pending ? m_desiredMode : m_enabled);
}

bool AirplaneController::isComingOn(const QString& path) const
{
    const auto late = m_late.constFind(path);
    return late != m_late.cend() && late->generation == 0 && !late->until.hasExpired();
}

void AirplaneController::write(const QString& key, bool value)
{
    m_targets.insert(key, value);
    // A change that failed can still arrive and undo a value that is right now, so this one follows it.
    m_owed.remove(adapterKeyAt(key));
    const auto late = m_late.constFind(key);
    const bool isWritten = late != m_late.cend() && late->generation != 0;
    const bool isUndone = isWritten && late->value != value;
    const bool canComeOn = value && isComingOn(key);
    if (isWritten) {
        // The user still wants the adapter on when this change asks for it again.
        Late replaced = *late;
        replaced.isWanted = replaced.isWanted && value;
        m_replaced.insert(key, replaced);
    }
    if (isWritten || (value && !canComeOn))
        m_late.remove(key);
    else if (late != m_late.cend()) {
        m_late[key].isWanted = value;
        m_late[key].isUnwanted = false;
    }
    if (radioValue(key) == value && !isUndone)
        return;
    const bool network = key == wifiKey || key == wwanKey;
    auto message =
        QDBusMessage::createMethodCall(network ? networkService : bluetoothService, network ? networkPath : key,
                                       radioPropertiesInterface, QStringLiteral("Set"));
    message << (network ? networkService : bluetoothInterface)
            << (network ? (key == wifiKey ? QStringLiteral("WirelessEnabled") : QStringLiteral("WwanEnabled"))
                        : QStringLiteral("Powered"))
            << QVariant::fromValue(QDBusVariant(value));
    const auto generation = m_generation;
    ++m_calls;
    auto* watcher = new QDBusPendingCallWatcher(m_bus.asyncCall(message, m_callMs), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher, generation, network, key, canComeOn] {
        const QDBusPendingReply<> reply = *watcher;
        watcher->deleteLater();
        if (generation != m_generation) {
            // A service that refuses a write of an old change does not do it later.
            if (reply.isError() && !isUnanswered(reply.error())) {
                for (auto* changes : {&m_late, &m_replaced}) {
                    if (changes->contains(key) && changes->value(key).generation == generation)
                        changes->remove(key);
                }
            }
            return;
        }
        --m_calls;
        // The service refused this write, but it can still turn the adapter on itself.
        if (reply.isError() && !isUnanswered(reply.error()) && canComeOn) {
            if (isBusy(reply.error()))
                m_busy.insert(key);
            else if (radioValue(key))
                keepOn(adapterKeyAt(key));
            if (!radioValue(key)) {
                m_late[key].value = true;
                m_late[key].until = QDeadlineTimer(m_lateMs);
                m_late[key].isWanted = true;
            }
        }
        // The service already turns this adapter on, so its new state is the answer.
        if (reply.isError() && !(canComeOn && isBusy(reply.error()))) {
            // Other writes may already have succeeded. Keep the snapshot so
            // the explicit Restore action can undo just this operation.
            m_wayBack = PhosphorI18n::tr("You can also restore the previous settings.");
            const QDBusError error = reply.error();
            m_error = writeError(m_targets, key, isUnanswered(error) || canComeOn);
            m_failureReason = reasonOf(error);
            if (!isUnanswered(error)) {
                m_refused.insert(key);
            }
            qCWarning(lcAirplane) << "Could not change" << key << error.name() << error.message();
        }
        if (network)
            m_network->refresh();
        finishIfReady();
        publish();
    });
}

void AirplaneController::finishIfReady()
{
    if (!m_pending || m_batch || m_calls > 0)
        return;
    if (!m_error.isEmpty()) {
        if (m_error == networkMissing() && m_network->available()) {
            m_error = PhosphorI18n::tr("Some radios did not confirm the change. Check their states.");
            m_wayBack = PhosphorI18n::tr("You can also restore the previous settings.");
            m_failureReason = PhosphorI18n::tr("The radio service restarted.");
        }
        fail(m_error, m_failureReason);
        return;
    }
    if ((m_targets.contains(wifiKey) || m_targets.contains(wwanKey)) && !m_network->available())
        return;
    for (auto it = m_targets.cbegin(); it != m_targets.cend(); ++it) {
        if (radioValue(it.key()) != it.value())
            return;
    }
    m_timeout.stop();
    m_pending = false;
    const auto targets = std::exchange(m_targets, {});
    m_enabled = m_desiredMode;
    if (m_enabled && (wifiEnabled() || wwanEnabled() || (!m_allowBluetooth && bluetoothEnabled()))) {
        m_enabled = false;
        if (m_isModeRequest) {
            // A radio appeared or came on while the others changed. The states from before stay for the way back.
            fail(PhosphorI18n::tr("Another radio is on. Try again."), PhosphorI18n::tr("Another radio is on."));
            return;
        }
        if (!m_isNetworkLate || (!m_allowBluetooth && bluetoothEnabled()))
            clearSnapshot();
    }
    if (m_restoring) {
        // An adapter that is away gets its state when it comes back. One that just appeared can still come on.
        // Nobody chose the state of a new adapter.
        for (auto it = m_savedBluetooth.cbegin(); it != m_savedBluetooth.cend(); ++it) {
            if (!m_newBluetooth.contains(it.key()))
                m_owed.insert(it.key(), it.value());
        }
    }
    if (m_restoring || m_clearOnSuccess)
        clearSnapshot();
    if (m_snapshot && !m_enabled && !m_wasEnabled) {
        for (auto it = targets.cbegin(); it != targets.cend(); ++it)
            forgetSaved(it.key());
    }
    m_restoring = false;
    end({});
}

void AirplaneController::fail(const QString& message, const QString& reason)
{
    const auto generation = m_generation++;
    m_timeout.stop();
    m_pending = false;
    m_batch = false;
    m_calls = 0;
    // A service can still do these after the failure.
    for (auto it = m_targets.cbegin(); it != m_targets.cend(); ++it) {
        if (m_refused.contains(it.key()) || radioValue(it.key()) == *it)
            continue;
        const Late old = m_late.value(it.key());
        if (m_busy.contains(it.key()) && old.isWanted && !old.until.hasExpired())
            continue;
        m_late.insert(
            it.key(),
            {.value = *it, .generation = generation, .isWanted = old.isWanted || m_replaced.value(it.key()).isWanted});
    }
    // The write before can still arrive when the service refused the new one.
    for (auto it = m_replaced.cbegin(); it != m_replaced.cend(); ++it) {
        if (!m_late.contains(it.key()))
            m_late.insert(it.key(), *it);
    }
    m_replaced.clear();
    // One radio that a service refuses does not end airplane mode. But when a radio can still come on later, because
    // its service did not answer or turns a new adapter on, airplane mode ends and the way back stays.
    const bool canStillChange = std::ranges::any_of(m_late, [](const Late& late) {
        return !late.until.hasExpired();
    });
    const bool isOneRadio = !m_isModeRequest && !m_restoring;
    if (isOneRadio)
        m_allowBluetooth = m_allowedBluetooth;
    m_enabled = m_enabled && isOneRadio && !canStillChange && !wifiEnabled() && !wwanEnabled()
        && (m_allowBluetooth || !bluetoothEnabled());
    m_restoring = false;
    m_targets.clear();
    // Another failure can come after a refused write.
    if (message != m_error)
        m_wayBack.clear();
    m_error = message;
    m_failureReason = reason;
    end(std::unexpected(RadioError::Failed));
}

void AirplaneController::noteAdapterRequest(const QString& path, bool enabled)
{
    // A change that runs already decides about the adapter.
    if (!isComingOn(path) || (m_pending && m_targets.contains(path)))
        return;
    m_late[path].isWanted = enabled;
    m_late[path].isUnwanted = !enabled;
}

void AirplaneController::setEnabled(bool value)
{
    requestAirplaneMode(value, {});
}

void AirplaneController::requestAirplaneMode(bool value, RadioDone done)
{
    if (const auto refused = refusal(available(), true)) {
        answer(done, std::unexpected(*refused));
        return;
    }
    // Off also goes back after a change that failed in the middle.
    if (!value && m_snapshot) {
        requestRestore(std::move(done));
        return;
    }
    if (m_enabled == value) {
        answer(done, {});
        return;
    }
    // After a failure, the states from before the first request stay. A radio that was not there then is new.
    m_snapshot = true;
    if (m_network->available()) {
        if (!m_savedWifi)
            m_savedWifi = wifiEnabled();
        if (!m_savedWwan && m_network->wwanSupported())
            m_savedWwan = wwanEnabled();
    }
    for (auto* adapter : m_bluetooth->adapters()) {
        const auto key = adapterKey(adapter);
        if (!m_savedBluetooth.contains(key)) {
            m_savedBluetooth.insert(key, adapter->powered());
            if (isComingOn(adapter->dbusPath()) && !m_late.value(adapter->dbusPath()).isUnwanted
                && !m_owed.contains(key))
                m_newBluetooth.insert(key);
        }
    }
    m_allowBluetooth = false;
    begin(true, std::move(done));
    m_isModeRequest = true;
    if (m_network->available()) {
        write(wifiKey, false);
        if (m_network->wwanSupported())
            write(wwanKey, false);
    }
    for (auto* adapter : m_bluetooth->adapters())
        write(adapter->dbusPath(), false);
    m_batch = false;
    finishIfReady();
    publish();
}

void AirplaneController::restoreRadios()
{
    requestRestore({});
}

void AirplaneController::requestRestore(RadioDone done)
{
    if (const auto refused = refusal(true, true)) {
        answer(done, std::unexpected(*refused));
        return;
    }
    if (!m_snapshot) {
        answer(done, std::unexpected(RadioError::NothingToRestore));
        return;
    }
    begin(false, std::move(done));
    m_restoring = true;
    if (m_savedWifi || m_savedWwan) {
        if (!m_network->available()) {
            m_error = networkMissing();
            m_wayBack = PhosphorI18n::tr("Restore the previous settings when it returns.");
            m_failureReason = m_error;
        } else {
            if (m_savedWifi)
                write(wifiKey, *m_savedWifi);
            if (m_savedWwan && m_network->wwanSupported())
                write(wwanKey, *m_savedWwan);
        }
    }
    for (auto* adapter : m_bluetooth->adapters()) {
        const QString key = adapterKey(adapter);
        // The way back is the last request now.
        if (const auto late = m_late.find(adapter->dbusPath()); late != m_late.end())
            late->isUnwanted = false;
        // Its service still decides the state of a new adapter.
        if (m_newBluetooth.contains(key) && isComingOn(adapter->dbusPath()))
            m_savedBluetooth.remove(key);
        const auto saved = m_savedBluetooth.constFind(key);
        if (saved != m_savedBluetooth.cend())
            write(adapter->dbusPath(), *saved);
    }
    m_batch = false;
    finishIfReady();
    publish();
}

std::optional<RadioError> AirplaneController::refusal(bool isAvailable, bool isHardwareOn) const
{
    if (m_pending)
        return RadioError::Busy;
    if (!isAvailable)
        return RadioError::Unavailable;
    if (!isHardwareOn)
        return RadioError::HardwareBlocked;
    return std::nullopt;
}

void AirplaneController::setWifiEnabled(bool value)
{
    requestWifi(value, {});
}

void AirplaneController::requestWifi(bool value, RadioDone done)
{
    if (const auto refused = refusal(wifiAvailable(), !value || wifiHardwareEnabled())) {
        answer(done, std::unexpected(*refused));
        return;
    }
    begin(value ? false : m_enabled, std::move(done));
    // It ends airplane mode. After a failure, the other radios keep their saved states.
    m_clearOnSuccess = value && m_wasEnabled;
    write(wifiKey, value);
    m_batch = false;
    finishIfReady();
    publish();
}

void AirplaneController::setWwanEnabled(bool value)
{
    requestWwan(value, {});
}

void AirplaneController::requestWwan(bool value, RadioDone done)
{
    if (const auto refused = refusal(wwanAvailable(), !value || wwanHardwareEnabled())) {
        answer(done, std::unexpected(*refused));
        return;
    }
    begin(value ? false : m_enabled, std::move(done));
    // It ends airplane mode. After a failure, the other radios keep their saved states.
    m_clearOnSuccess = value && m_wasEnabled;
    write(wwanKey, value);
    m_batch = false;
    finishIfReady();
    publish();
}

void AirplaneController::setBluetoothEnabled(bool value)
{
    requestBluetooth(value, {});
}

void AirplaneController::requestBluetooth(bool value, RadioDone done)
{
    if (const auto refused = refusal(bluetoothAvailable(), true)) {
        answer(done, std::unexpected(*refused));
        return;
    }
    begin(m_enabled, std::move(done));
    m_allowBluetooth = value;
    for (auto* adapter : m_bluetooth->adapters()) {
        write(adapter->dbusPath(), value);
        if (!value && isComingOn(adapter->dbusPath()))
            m_late[adapter->dbusPath()].isUnwanted = true;
    }
    m_batch = false;
    finishIfReady();
    publish();
}
}
