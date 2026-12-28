// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/BluetoothIpcTarget.h"

#include "AirplaneController.h"

#include <PhosphorIpc/IpcProtocol.h>
#include <PhosphorServiceBluetooth/BluetoothAdapter.h>
#include <PhosphorServiceBluetooth/BluetoothDevice.h>
#include <PhosphorServiceBluetooth/BluetoothHost.h>

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>

#include <algorithm>
#include <utility>

namespace PhosphorShellApp {

using PhosphorIpc::IpcArgumentInfo;
using PhosphorIpc::IpcErrorInfo;
using PhosphorIpc::IpcFunctionInfo;
using PhosphorIpc::IpcLockClass;
using PhosphorIpc::IpcResultField;
using PhosphorServiceBluetooth::BluetoothAdapter;
using PhosphorServiceBluetooth::BluetoothDevice;
using PhosphorServiceBluetooth::BluetoothHost;

namespace {

constexpr int kChangeMs = 30000;
constexpr int kSearchStartMs = 5000;
constexpr int kMaxScanSeconds = 60;
const QString kBluetoothPanel = QStringLiteral("lambentctl call panels.show quick-settings bluetooth");

QList<IpcResultField> bluetoothDeviceFields()
{
    const QString boolean = QStringLiteral("boolean");
    const QString text = QStringLiteral("string");
    return {{.name = QStringLiteral("address"),
             .description = QStringLiteral("The address, such as 00:1A:7D:DA:71:13."),
             .type = text,
             .isPrivate = true},
            {.name = QStringLiteral("name"), .type = text, .isPrivate = true},
            {.name = QStringLiteral("kind"),
             .description = QStringLiteral("The kind as BlueZ tells it, such as audio-headset. null: not known."),
             .type = text},
            {.name = QStringLiteral("paired"), .type = boolean},
            {.name = QStringLiteral("trusted"),
             .description = QStringLiteral("The device can connect by itself."),
             .type = boolean},
            {.name = QStringLiteral("connected"), .type = boolean},
            {.name = QStringLiteral("battery"),
             .description = QStringLiteral("null: not known."),
             .type = QStringLiteral("integer"),
             .unit = QStringLiteral("%")}};
}

IpcErrorInfo noBluetooth()
{
    return {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable),
            .description = QStringLiteral("Bluetooth is off or not there.")};
}

IpcFunctionInfo deviceFunction(const QString& name, const QString& description, const QList<IpcArgumentInfo>& arguments,
                               const QList<IpcErrorInfo>& errors)
{
    const IpcArgumentInfo address{.name = QStringLiteral("address"),
                                  .description = QStringLiteral("The address of the device, as devices gives it.")};
    const QList<IpcErrorInfo> common{
        {.code = QString::fromLatin1(ShellErrorCode::NoDevice),
         .description = QStringLiteral("There is no device with this address.")},
        {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Busy),
         .description = QStringLiteral("Another change of the device waits for its answer.")},
        {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::CallFailed),
         .description = QStringLiteral("The device did not answer, or the Bluetooth service refused.")}};
    return {.name = name,
            .lockClass = IpcLockClass::Refused,
            .timeoutMs = kChangeMs + 2000,
            .description = description,
            .arguments = QList<IpcArgumentInfo>{address} + arguments,
            .result = {.description = QStringLiteral("The new state of the device."),
                       .type = QStringLiteral("object"),
                       .fields = bluetoothDeviceFields()},
            .errors = common + errors};
}

QList<IpcFunctionInfo> bluetoothFunctions()
{
    const QString boolean = QStringLiteral("boolean");
    IpcFunctionInfo forget = deviceFunction(
        QStringLiteral("forget"), QStringLiteral("Removes a device. Pair it again before you can use it."),
        {{.name = QStringLiteral("confirm"),
          .description = QStringLiteral("true removes the device. Without it, nothing changes."),
          .defaultValue = false}},
        {{.code = QString::fromLatin1(PhosphorIpc::ErrorCode::NotConfirmed),
          .description = QStringLiteral("confirm is not true.")},
         noBluetooth()});
    forget.result = {.type = QStringLiteral("object"),
                     .fields = {{.name = QStringLiteral("address"), .type = QStringLiteral("string")}}};
    return {
        {.name = QStringLiteral("status"),
         .lockClass = IpcLockClass::Allowed,
         .description = QStringLiteral("The state of Bluetooth."),
         .result = {.fields = {{.name = QStringLiteral("available"),
                                .description = QStringLiteral("The computer has Bluetooth."),
                                .type = boolean},
                               {.name = QStringLiteral("enabled"), .type = boolean},
                               {.name = QStringLiteral("discovering"),
                                .description = QStringLiteral("A search for devices runs."),
                                .type = boolean},
                               {.name = QStringLiteral("connectedCount"),
                                .description = QStringLiteral("The number of connected devices."),
                                .type = QStringLiteral("integer")}}}},
        {.name = QStringLiteral("devices"),
         .lockClass = IpcLockClass::Reduced,
         .description = QStringLiteral("The paired devices, and the ones that a search found."),
         .result = {.fields = bluetoothDeviceFields()}},
        {.name = QStringLiteral("scan"),
         .lockClass = IpcLockClass::Refused,
         .timeoutMs = (kMaxScanSeconds * 1000) + 2000,
         .description = QStringLiteral("Searches for devices, and answers when the time is over."),
         .arguments = {{.name = QStringLiteral("seconds"),
                        .description = QStringLiteral("How long the search runs."),
                        .defaultValue = 10,
                        .minimum = 1,
                        .maximum = kMaxScanSeconds,
                        .unit = QStringLiteral("s")}},
         .result = {.description = QStringLiteral("The devices, as devices gives them."),
                    .type = QStringLiteral("array"),
                    .fields = bluetoothDeviceFields()},
         .errors = {noBluetooth(),
                    {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Busy),
                     .description = QStringLiteral("Another search of a command runs.")},
                    {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::CallFailed),
                     .description = QStringLiteral("The Bluetooth service refused the search.")}}},
        deviceFunction(QStringLiteral("connect"),
                       QStringLiteral("Connects a paired device, and answers when it is connected."), {},
                       {noBluetooth(),
                        {.code = QString::fromLatin1(ShellErrorCode::NotPaired),
                         .description = QStringLiteral("The device is not paired. Pair it in the Bluetooth panel.")}}),
        deviceFunction(QStringLiteral("disconnect"),
                       QStringLiteral("Disconnects a device. This can be the keyboard or the mouse of the computer."),
                       {}, {}),
        deviceFunction(QStringLiteral("setTrusted"), QStringLiteral("Lets a device connect by itself, or stops it."),
                       {{.name = QStringLiteral("trusted"),
                         .description = QStringLiteral("true lets the device connect by itself.")}},
                       {}),
        forget,
    };
}

QString nameOf(const BluetoothDevice& device)
{
    return !device.alias().isEmpty() ? device.alias() : !device.name().isEmpty() ? device.name() : device.address();
}

QJsonObject stateOf(const BluetoothDevice& device, bool withNames)
{
    const QJsonValue unknown(QJsonValue::Null);
    const int battery = device.batteryPercentage();
    QJsonObject state{{QStringLiteral("kind"), device.icon().isEmpty() ? unknown : QJsonValue(device.icon())},
                      {QStringLiteral("paired"), device.paired()},
                      {QStringLiteral("trusted"), device.trusted()},
                      {QStringLiteral("connected"), device.connected()},
                      {QStringLiteral("battery"), battery < 0 ? unknown : QJsonValue(battery)}};
    if (withNames) {
        state.insert(QStringLiteral("address"), device.address());
        state.insert(QStringLiteral("name"), nameOf(device));
    }
    return state;
}

} // namespace

BluetoothIpcTarget::BluetoothIpcTarget(const ShellIpcContext& context)
    : StatusIpcTarget(
          context, QStringLiteral("bluetooth"), bluetoothFunctions(),
          QStringLiteral("Bluetooth has another state. It also comes after an unlock, when devices left out the "
                         "names."),
          QStringLiteral("The new state, as status gives it."),
          {{.name = QStringLiteral("devicesChanged"),
            .description = QStringLiteral(
                "A device comes, goes or changes. It also comes after an unlock, when devices left out the names."),
            .arguments = {{.name = QStringLiteral("state"),
                           .description = QStringLiteral(
                               "The devices, as devices gives them, but without the address and the name.")}},
            .query = QStringLiteral("devices")}})
    , m_host(context.airplane->bluetooth())
{
    m_devicesEvent = makeEvent(
        &BluetoothIpcTarget::devicesChanged,
        [this] {
            return QJsonValue(list(true));
        },
        std::function([this] {
            return list(false);
        }));
    for (auto signal : {&BluetoothHost::deviceAdded, &BluetoothHost::deviceRemoved}) {
        QObject::connect(m_host, signal, m_devicesEvent, &QueryEvent::schedule);
    }
    m_scanEnd.setSingleShot(true);
    QObject::connect(&m_scanEnd, &QTimer::timeout, this, [this] {
        endScan(QString());
    });
    QObject::connect(m_host, &BluetoothHost::adapterAdded, this, [this](BluetoothAdapter* adapter) {
        watchAdapter(adapter);
        scheduleEvent();
    });
    QObject::connect(m_host, &BluetoothHost::adapterRemoved, this, [this](BluetoothAdapter* adapter) {
        const QString prefix = adapter->dbusPath() + u'/';
        const auto removal = std::ranges::find_if(m_tasks, [&prefix](const auto& entry) {
            return entry.second.change == Change::Forget && entry.first.startsWith(prefix);
        });
        if (removal != m_tasks.end()) {
            failTask(QString(removal->first), PhosphorIpc::ErrorCode::CallFailed,
                     QStringLiteral("The Bluetooth adapter went away before the device was removed."));
        }
        scheduleEvent();
    });
    QObject::connect(m_host, &BluetoothHost::deviceAdded, this, [this](BluetoothDevice* device) {
        watchDevice(device);
        scheduleEvent();
    });
    QObject::connect(m_host, &BluetoothHost::deviceRemoved, this, [this](BluetoothDevice* device) {
        const QString path = device->dbusPath();
        if (const auto task = m_tasks.find(path); task != m_tasks.end()) {
            if (task->second.change == Change::Forget) {
                task->second.isGone = true;
                settleRemoval(path);
            } else {
                failTask(path, ShellErrorCode::NoDevice, QStringLiteral("The device was removed."));
            }
        }
        scheduleEvent();
    });
    for (BluetoothAdapter* adapter : m_host->adapters()) {
        watchAdapter(adapter);
    }
    for (BluetoothDevice* device : m_host->devices()) {
        watchDevice(device);
    }
    rememberStatus();
}

BluetoothIpcTarget::~BluetoothIpcTarget()
{
    if (m_scan) {
        QDBusConnection::disconnectFromBus(m_scan->bus);
    }
}

void BluetoothIpcTarget::watchAdapter(BluetoothAdapter* adapter)
{
    for (auto signal : {&BluetoothAdapter::poweredChanged, &BluetoothAdapter::discoveringChanged}) {
        QObject::connect(adapter, signal, this, [this] {
            scheduleEvent();
        });
    }
    QObject::connect(adapter, &BluetoothAdapter::operationFinished, this,
                     [this](const QString& operation, const QString& errorName) {
                         if (operation != QLatin1String("RemoveDevice")) {
                             return;
                         }
                         // The answer does not name the device, so one removal runs at a time.
                         const auto task = std::ranges::find_if(m_tasks, [](const auto& entry) {
                             return entry.second.change == Change::Forget;
                         });
                         if (task == m_tasks.end()) {
                             return;
                         }
                         const QString path = task->first;
                         if (errorName.isEmpty()) {
                             task->second.isAnswered = true;
                             settleRemoval(path);
                         } else {
                             failTask(path, PhosphorIpc::ErrorCode::CallFailed,
                                      QStringLiteral("The Bluetooth service refused the change (%1).").arg(errorName));
                         }
                     });
}

void BluetoothIpcTarget::watchDevice(BluetoothDevice* device)
{
    for (auto signal :
         {&BluetoothDevice::addressChanged, &BluetoothDevice::nameChanged, &BluetoothDevice::aliasChanged,
          &BluetoothDevice::iconChanged, &BluetoothDevice::pairedChanged, &BluetoothDevice::trustedChanged,
          &BluetoothDevice::connectedChanged, &BluetoothDevice::batteryPercentageChanged}) {
        QObject::connect(device, signal, m_devicesEvent, &QueryEvent::schedule);
    }
    for (auto signal : {&BluetoothDevice::connectedChanged, &BluetoothDevice::trustedChanged}) {
        QObject::connect(device, signal, this, [this, device] {
            settle(*device);
            scheduleEvent();
        });
    }
    QObject::connect(
        device, &BluetoothDevice::operationFinished, this,
        [this, device](const QString& operation, const QString& errorName) {
            const auto task = m_tasks.find(device->dbusPath());
            if (task == m_tasks.end()) {
                return;
            }
            const auto isOwn = [&operation](Change change) {
                switch (change) {
                case Change::Connect:
                    return operation == QLatin1String("Connect");
                case Change::Disconnect:
                    return operation == QLatin1String("Disconnect");
                case Change::Trust:
                case Change::Distrust:
                    return operation == QLatin1String("Trusted");
                case Change::Forget:
                    break;
                }
                return false;
            };
            if (!isOwn(task->second.change)) {
                return;
            }
            if (!errorName.isEmpty()) {
                failTask(
                    device->dbusPath(), PhosphorIpc::ErrorCode::CallFailed,
                    QStringLiteral("The change of the device \"%1\" failed (%2).").arg(nameOf(*device), errorName));
                return;
            }
            task->second.isAnswered = true;
            settle(*device);
        });
}

QJsonObject BluetoothIpcTarget::status() const
{
    const auto adapters = m_host->adapters();
    const auto devices = m_host->devices();
    return {{QStringLiteral("available"), !adapters.isEmpty()},
            {QStringLiteral("enabled"), std::ranges::any_of(adapters, &BluetoothAdapter::powered)},
            {QStringLiteral("discovering"), std::ranges::any_of(adapters, &BluetoothAdapter::discovering)},
            {QStringLiteral("connectedCount"), int(std::ranges::count_if(devices, &BluetoothDevice::connected))}};
}

QJsonArray BluetoothIpcTarget::list(bool withNames) const
{
    auto devices = m_host->devices();
    // The connected devices go first, and the new ones last.
    std::ranges::stable_sort(devices, std::ranges::less{}, [](const BluetoothDevice* device) {
        return device->connected() ? 0 : device->paired() ? 1 : 2;
    });
    QJsonArray result;
    for (const BluetoothDevice* device : std::as_const(devices)) {
        result.append(stateOf(*device, withNames));
    }
    return result;
}

QJsonArray BluetoothIpcTarget::devices() const
{
    const bool withNames = !isReduced();
    const QJsonArray result = list(withNames);
    if (!withNames && !result.isEmpty()) {
        rememberLeftOut();
        m_devicesEvent->rememberLeftOut();
    }
    return result;
}

BluetoothAdapter* BluetoothIpcTarget::adapterOf(const BluetoothDevice& device) const
{
    const auto adapters = m_host->adapters();
    const auto adapter = std::ranges::find(adapters, device.adapter(), &BluetoothAdapter::dbusPath);
    return adapter == adapters.cend() ? nullptr : *adapter;
}

BluetoothDevice* BluetoothIpcTarget::find(const QString& address)
{
    // Two adapters can know one device. The one that has it connected or
    // paired counts.
    const auto rank = [](const BluetoothDevice& device) {
        return int(device.connected()) * 2 + int(device.paired());
    };
    BluetoothDevice* found = nullptr;
    for (BluetoothDevice* device : m_host->devices()) {
        if (device->address().compare(address, Qt::CaseInsensitive) == 0 && (!found || rank(*device) > rank(*found))) {
            found = device;
        }
    }
    if (!found) {
        fail(ShellErrorCode::NoDevice,
             QStringLiteral("There is no Bluetooth device \"%1\". bluetooth.scan searches for devices.").arg(address));
    }
    return found;
}

bool BluetoothIpcTarget::start(const BluetoothDevice& device, Change change)
{
    const QString path = device.dbusPath();
    const bool isRemoving = change == Change::Forget && std::ranges::any_of(m_tasks, [](const auto& entry) {
                                return entry.second.change == Change::Forget;
                            });
    if (m_tasks.contains(path) || isRemoving) {
        fail(PhosphorIpc::ErrorCode::Busy, QStringLiteral("Another change waits for its answer."));
        return false;
    }
    auto deadline = std::make_unique<QTimer>();
    deadline->setSingleShot(true);
    // Queued, because the answer deletes the timer.
    QObject::connect(
        deadline.get(), &QTimer::timeout, this,
        [this, path] {
            failTask(path, PhosphorIpc::ErrorCode::CallFailed, QStringLiteral("The device did not answer."));
        },
        Qt::QueuedConnection);
    deadline->start(kChangeMs);
    m_tasks.emplace(
        path,
        Task{.reply = deferReply(), .change = change, .address = device.address(), .deadline = std::move(deadline)});
    return true;
}

void BluetoothIpcTarget::settle(const BluetoothDevice& device)
{
    const auto entry = m_tasks.find(device.dbusPath());
    if (entry == m_tasks.end() || !entry->second.isAnswered) {
        return;
    }
    const auto isDone = [&device](Change change) {
        switch (change) {
        case Change::Connect:
            return device.connected();
        case Change::Disconnect:
            return !device.connected();
        case Change::Trust:
            return device.trusted();
        case Change::Distrust:
            return !device.trusted();
        case Change::Forget:
            break;
        }
        return false;
    };
    if (isDone(entry->second.change)) {
        finishTask(device.dbusPath(), stateOf(device, true));
    }
}

void BluetoothIpcTarget::settleRemoval(const QString& path)
{
    const auto entry = m_tasks.find(path);
    if (entry != m_tasks.end() && entry->second.isAnswered && entry->second.isGone) {
        finishTask(path, {{QStringLiteral("address"), QString(entry->second.address)}});
    }
}

void BluetoothIpcTarget::finishTask(const QString& path, const QJsonObject& result)
{
    if (auto task = m_tasks.extract(path)) {
        task.mapped().reply.finish(result);
    }
}

void BluetoothIpcTarget::failTask(const QString& path, const char* code, const QString& message)
{
    if (auto task = m_tasks.extract(path)) {
        task.mapped().reply.fail(QString::fromLatin1(code), message);
    }
}

void BluetoothIpcTarget::connect(const QString& address)
{
    BluetoothDevice* device = find(address);
    if (!device) {
        return;
    }
    const BluetoothAdapter* adapter = adapterOf(*device);
    if (!adapter || !adapter->powered()) {
        fail(PhosphorIpc::ErrorCode::Unavailable, QStringLiteral("Bluetooth is off. radios.setBluetooth turns it on."));
        return;
    }
    if (!device->paired()) {
        fail(ShellErrorCode::NotPaired,
             QStringLiteral("The device \"%1\" is not paired. Pair it in the Bluetooth panel: %2")
                 .arg(nameOf(*device), kBluetoothPanel));
        return;
    }
    if (!start(*device, Change::Connect)) {
        return;
    }
    if (device->connected()) {
        finishTask(device->dbusPath(), stateOf(*device, true));
        return;
    }
    device->connectDevice();
}

void BluetoothIpcTarget::disconnect(const QString& address)
{
    BluetoothDevice* device = find(address);
    if (!device || !start(*device, Change::Disconnect)) {
        return;
    }
    if (!device->connected()) {
        finishTask(device->dbusPath(), stateOf(*device, true));
        return;
    }
    device->disconnectDevice();
}

void BluetoothIpcTarget::setTrusted(const QString& address, bool trusted)
{
    BluetoothDevice* device = find(address);
    if (!device || !start(*device, trusted ? Change::Trust : Change::Distrust)) {
        return;
    }
    if (device->trusted() == trusted) {
        finishTask(device->dbusPath(), stateOf(*device, true));
        return;
    }
    device->setTrusted(trusted);
}

void BluetoothIpcTarget::forget(const QString& address, bool confirm)
{
    BluetoothDevice* device = find(address);
    if (!device) {
        return;
    }
    if (!confirm) {
        fail(PhosphorIpc::ErrorCode::NotConfirmed,
             QStringLiteral("This removes the device \"%1\". Set confirm to true to do it.").arg(nameOf(*device)));
        return;
    }
    BluetoothAdapter* adapter = adapterOf(*device);
    if (!adapter) {
        fail(PhosphorIpc::ErrorCode::Unavailable, QStringLiteral("The Bluetooth adapter of the device is gone."));
        return;
    }
    if (start(*device, Change::Forget)) {
        adapter->removeDevice(device->dbusPath());
    }
}

void BluetoothIpcTarget::scan(int seconds)
{
    if (!acceptArgument(QLatin1StringView("scan"), QLatin1StringView("seconds"), seconds)) {
        return;
    }
    if (m_scan) {
        fail(PhosphorIpc::ErrorCode::Busy, QStringLiteral("Another search runs."));
        return;
    }
    QStringList adapters;
    for (const BluetoothAdapter* adapter : m_host->adapters()) {
        if (adapter->powered()) {
            adapters.append(adapter->dbusPath());
        }
    }
    if (adapters.isEmpty()) {
        fail(PhosphorIpc::ErrorCode::Unavailable,
             QStringLiteral("Bluetooth is off or not there. radios.setBluetooth turns it on."));
        return;
    }
    // BlueZ gives each connection to the bus a search of its own. So this one
    // does not end the search of the panel, and the panel does not end it.
    const QString name = QStringLiteral("lambentctl-bluetooth-scan-%1").arg(++m_scans);
    QDBusConnection bus = QDBusConnection::connectToBus(QDBusConnection::SystemBus, name);
    m_scan = Scan{.reply = deferReply(), .bus = name, .adapters = adapters};
    m_scanEnd.start(seconds * 1000);
    for (const QString& adapter : std::as_const(adapters)) {
        const auto message =
            QDBusMessage::createMethodCall(QStringLiteral("org.bluez"), adapter, QStringLiteral("org.bluez.Adapter1"),
                                           QStringLiteral("StartDiscovery"));
        auto* watcher = new QDBusPendingCallWatcher(bus.asyncCall(message, kSearchStartMs), this);
        QObject::connect(watcher, &QDBusPendingCallWatcher::finished, this,
                         [this, name, adapter](QDBusPendingCallWatcher* call) {
                             call->deleteLater();
                             const QDBusPendingReply<> reply = *call;
                             if (!reply.isError() || !m_scan || m_scan->bus != name) {
                                 return;
                             }
                             // The search goes on while one adapter does it.
                             m_scan->adapters.removeOne(adapter);
                             if (m_scan->adapters.isEmpty()) {
                                 endScan(reply.error().name());
                             }
                         });
    }
}

void BluetoothIpcTarget::endScan(const QString& error)
{
    m_scanEnd.stop();
    auto scan = std::exchange(m_scan, std::nullopt);
    // BlueZ ends the search when its connection closes.
    QDBusConnection::disconnectFromBus(scan->bus);
    if (!error.isEmpty()) {
        scan->reply.fail(QString::fromLatin1(PhosphorIpc::ErrorCode::CallFailed),
                         QStringLiteral("The Bluetooth service refused the search (%1).").arg(error));
        return;
    }
    scan->reply.finish(list(true));
}

} // namespace PhosphorShellApp
