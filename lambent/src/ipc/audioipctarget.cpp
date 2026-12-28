// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "ipc/AudioIpcTarget.h"

#include "OsdController.h"

#include <PhosphorIpc/IpcRouter.h>
#include <PhosphorIpc/IpcProtocol.h>

#include <algorithm>

namespace PhosphorShellApp {

using PhosphorIpc::IpcArgumentInfo;
using PhosphorIpc::IpcErrorInfo;
using PhosphorIpc::IpcFunctionInfo;
using PhosphorIpc::IpcLockClass;
using PhosphorIpc::IpcResultField;

namespace {

IpcErrorInfo noServiceError()
{
    return {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable),
            .description = QStringLiteral("The audio service does not answer.")};
}

IpcErrorInfo noChangeError()
{
    return {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::Unavailable),
            .description = QStringLiteral(
                "The audio service does not answer, has not told the volume yet, or cannot make the change now.")};
}

IpcErrorInfo noDeviceError()
{
    return {.code = QString::fromLatin1(ShellErrorCode::NoDevice),
            .description = QStringLiteral("There is no such device, or no default one.")};
}

IpcErrorInfo noStreamError()
{
    return {.code = QString::fromLatin1(ShellErrorCode::NoStream),
            .description = QStringLiteral("No stream has the ID.")};
}

IpcArgumentInfo percentArgument()
{
    return {.name = QStringLiteral("percent"),
            .description = QStringLiteral("The volume."),
            .minimum = 0,
            .maximum = 100,
            .unit = QStringLiteral("%")};
}

IpcArgumentInfo deltaArgument()
{
    return {.name = QStringLiteral("delta"),
            .description = QStringLiteral("The step. The volume stops at 0 and 100."),
            .minimum = -100,
            .maximum = 100,
            .unit = QStringLiteral("%")};
}

IpcArgumentInfo mutedArgument()
{
    return {.name = QStringLiteral("muted"), .description = QStringLiteral("True turns the sound off.")};
}

IpcArgumentInfo showOsdArgument()
{
    return {.name = QStringLiteral("showOsd"),
            .description = QStringLiteral("Also shows the new state for a short time, when no panel is open."),
            .defaultValue = true};
}

IpcArgumentInfo streamArgument()
{
    return {.name = QStringLiteral("streamId"), .description = QStringLiteral("The ID of a stream.")};
}

QList<IpcResultField> deviceFields()
{
    return {{.name = QStringLiteral("id"), .type = QStringLiteral("string")},
            {.name = QStringLiteral("name"), .type = QStringLiteral("string")},
            {.name = QStringLiteral("volume"),
             .description = QStringLiteral("null: it is not known yet."),
             .type = QStringLiteral("integer"),
             .unit = QStringLiteral("%")},
            {.name = QStringLiteral("muted"), .type = QStringLiteral("boolean")}};
}

QList<IpcResultField> streamFields()
{
    return {{.name = QStringLiteral("id"), .type = QStringLiteral("string")},
            {.name = QStringLiteral("app"), .type = QStringLiteral("string")},
            {.name = QStringLiteral("title"), .type = QStringLiteral("string")},
            {.name = QStringLiteral("volume"),
             .description = QStringLiteral("null: it is not known yet."),
             .type = QStringLiteral("integer"),
             .unit = QStringLiteral("%")},
            {.name = QStringLiteral("muted"), .type = QStringLiteral("boolean")},
            {.name = QStringLiteral("outputId"),
             .description = QStringLiteral("Empty when the stream goes to the default output."),
             .type = QStringLiteral("string")}};
}

IpcFunctionInfo listOf(const QString& name, const QString& description)
{
    return {.name = name,
            .lockClass = IpcLockClass::Allowed,
            .description = description,
            .result = {.fields = {{.name = QStringLiteral("id"), .type = QStringLiteral("string")},
                                  {.name = QStringLiteral("name"), .type = QStringLiteral("string")},
                                  {.name = QStringLiteral("default"), .type = QStringLiteral("boolean")}}},
            .errors = {noServiceError()}};
}

IpcFunctionInfo deviceSetter(const QString& name, const QString& description, const QList<IpcArgumentInfo>& arguments)
{
    return {.name = name,
            .lockClass = IpcLockClass::Allowed,
            .description = description,
            .arguments = arguments,
            .result = {.description = QStringLiteral("The new state of the device."), .fields = deviceFields()},
            .errors = {noChangeError(), noDeviceError()}};
}

// The title of a stream tells what the user listens to, so all functions of
// the streams are refused while the session is locked.
IpcFunctionInfo streamSetter(const QString& name, const QString& description, const QList<IpcArgumentInfo>& arguments,
                             const QList<IpcErrorInfo>& errors = {})
{
    return {.name = name,
            .lockClass = IpcLockClass::Refused,
            .description = description,
            .arguments = QList<IpcArgumentInfo>{streamArgument()} + arguments,
            .result = {.description = QStringLiteral("The new state of the stream."), .fields = streamFields()},
            .errors = QList<IpcErrorInfo>{noChangeError(), noStreamError()} + errors};
}

QList<IpcFunctionInfo> audioFunctions()
{
    const QString chooses = QStringLiteral("The ID of the device.");
    return {
        {.name = QStringLiteral("status"),
         .lockClass = IpcLockClass::Allowed,
         .description = QStringLiteral("The default output and the default input."),
         .result = {.fields = {{.name = QStringLiteral("available"),
                                .description = QStringLiteral("The audio service answers."),
                                .type = QStringLiteral("boolean")},
                               {.name = QStringLiteral("output"),
                                .description = QStringLiteral(
                                    "id, name, volume and muted. null: there is none, or it is not known yet."),
                                .type = QStringLiteral("object")},
                               {.name = QStringLiteral("input"),
                                .description = QStringLiteral("As output, for the microphone."),
                                .type = QStringLiteral("object")}}}},
        listOf(QStringLiteral("outputs"), QStringLiteral("Every output.")),
        listOf(QStringLiteral("inputs"), QStringLiteral("Every input.")),
        {.name = QStringLiteral("streams"),
         .lockClass = IpcLockClass::Refused,
         .description = QStringLiteral("The sound of each app."),
         .result = {.fields = streamFields()},
         .errors = {noServiceError()}},
        deviceSetter(QStringLiteral("setVolume"), QStringLiteral("Sets the volume of the default output."),
                     {percentArgument(), showOsdArgument()}),
        deviceSetter(QStringLiteral("changeVolume"), QStringLiteral("Changes the volume of the default output."),
                     {deltaArgument(), showOsdArgument()}),
        deviceSetter(QStringLiteral("setMuted"), QStringLiteral("Turns the default output off or on."),
                     {mutedArgument(), showOsdArgument()}),
        deviceSetter(QStringLiteral("toggleMuted"), QStringLiteral("Turns the default output off, or on again."),
                     {showOsdArgument()}),
        deviceSetter(QStringLiteral("setInputVolume"), QStringLiteral("Sets the volume of the default input."),
                     {percentArgument(), showOsdArgument()}),
        deviceSetter(QStringLiteral("changeInputVolume"), QStringLiteral("Changes the volume of the default input."),
                     {deltaArgument(), showOsdArgument()}),
        deviceSetter(QStringLiteral("setInputMuted"), QStringLiteral("Turns the default input off or on."),
                     {mutedArgument(), showOsdArgument()}),
        deviceSetter(QStringLiteral("toggleInputMuted"), QStringLiteral("Turns the default input off, or on again."),
                     {showOsdArgument()}),
        deviceSetter(QStringLiteral("setOutput"), QStringLiteral("Makes an output the default one."),
                     {{.name = QStringLiteral("id"), .description = chooses}}),
        deviceSetter(QStringLiteral("setInput"), QStringLiteral("Makes an input the default one."),
                     {{.name = QStringLiteral("id"), .description = chooses}}),
        streamSetter(QStringLiteral("setStreamVolume"), QStringLiteral("Sets the volume of an app."),
                     {percentArgument()}),
        streamSetter(QStringLiteral("setStreamMuted"), QStringLiteral("Turns the sound of an app off or on."),
                     {mutedArgument()}),
        streamSetter(QStringLiteral("setStreamOutput"), QStringLiteral("Moves the sound of an app to an output."),
                     {{.name = QStringLiteral("outputId"),
                       .description = QStringLiteral("The ID of an output. An empty text is the default one."),
                       .defaultValue = QString()}},
                     {noDeviceError(),
                      {.code = QString::fromLatin1(PhosphorIpc::ErrorCode::NotSupported),
                       .description = QStringLiteral("The app does not let its sound move.")}}),
    };
}

QJsonValue percentOrNull(const std::optional<int>& volume)
{
    return volume ? QJsonValue(*volume) : QJsonValue(QJsonValue::Null);
}

QJsonValue levels(const QList<AudioDevice>& devices, const QString& id, bool withName)
{
    const auto found = std::ranges::find(devices, id, &AudioDevice::id);
    if (id.isEmpty() || found == devices.cend()) {
        return QJsonValue::Null;
    }
    QJsonObject object{{QStringLiteral("id"), found->id},
                       {QStringLiteral("volume"), percentOrNull(found->volume)},
                       {QStringLiteral("muted"), found->muted}};
    if (withName) {
        object.insert(QStringLiteral("name"), found->name);
    }
    return object;
}

/// The default output and the default input. The event leaves the names out.
QJsonObject defaults(const AudioState& state, bool withName)
{
    return {{QStringLiteral("output"), levels(state.outputs, state.outputId, withName)},
            {QStringLiteral("input"), levels(state.inputs, state.inputId, withName)}};
}

QJsonObject streamObject(const AudioStream& stream, bool withNames = true)
{
    QJsonObject object{{QStringLiteral("id"), stream.id},
                       {QStringLiteral("volume"), percentOrNull(stream.volume)},
                       {QStringLiteral("muted"), stream.muted},
                       {QStringLiteral("outputId"), stream.outputId}};
    if (withNames) {
        object.insert(QStringLiteral("app"), stream.app);
        object.insert(QStringLiteral("title"), stream.title);
    }
    return object;
}

QJsonArray deviceList(const AudioState& state, AudioControl::Kind kind, bool withNames)
{
    const bool isOutput = kind == AudioControl::Kind::Output;
    const QString& chosen = isOutput ? state.outputId : state.inputId;
    QJsonArray list;
    for (const AudioDevice& device : isOutput ? state.outputs : state.inputs) {
        QJsonObject object{{QStringLiteral("id"), device.id}, {QStringLiteral("default"), device.id == chosen}};
        if (withNames) {
            object.insert(QStringLiteral("name"), device.name);
        }
        list.append(object);
    }
    return list;
}

QJsonArray streamList(const AudioState& state, bool withNames)
{
    QJsonArray list;
    for (const AudioStream& stream : state.streams) {
        list.append(streamObject(stream, withNames));
    }
    return list;
}

} // namespace

AudioIpcTarget::AudioIpcTarget(const ShellIpcContext& context)
    : ShellIpcTarget(
          context, QStringLiteral("audio"), audioFunctions(),
          {{.name = QStringLiteral("changed"),
            .description = QStringLiteral("The default output or input is another one, or has another volume."),
            .arguments = {{.name = QStringLiteral("state"),
                           .description = QStringLiteral("output and input, each with id, volume and muted. null: "
                                                         "there is none, or it is not known yet.")}},
            .query = QStringLiteral("status")},
           {.name = QStringLiteral("outputsChanged"),
            .description = QStringLiteral("An output comes, goes, has another name or is the default one now."),
            .arguments = {{.name = QStringLiteral("state"),
                           .description = QStringLiteral("The outputs, each with id and default. Empty: there is none, "
                                                         "or the audio service does not answer.")}},
            .query = QStringLiteral("outputs")},
           {.name = QStringLiteral("inputsChanged"),
            .description = QStringLiteral("An input comes, goes, has another name or is the default one now."),
            .arguments = {{.name = QStringLiteral("state"),
                           .description = QStringLiteral("The inputs, each with id and default. Empty: there is none, "
                                                         "or the audio service does not answer.")}},
            .query = QStringLiteral("inputs")},
           {.name = QStringLiteral("streamsChanged"),
            .description =
                QStringLiteral("The sound of an app comes, goes or changes. The event does not tell the app."),
            .arguments = {{.name = QStringLiteral("state"),
                           .description = QStringLiteral("The sounds, each with id, volume, muted and outputId. Empty: "
                                                         "there is none, or the audio service does not answer.")}},
            .query = QStringLiteral("streams")}})
    , m_sent(defaults(context.audio->state(), false))
{
    connect(context.audio, &AudioControl::changed, this, &AudioIpcTarget::sendChanges);
    // A service that does not answer is not an empty list.
    using List = std::function<QJsonArray(const AudioState&, bool)>;
    const auto follow = [this](void (AudioIpcTarget::*signal)(const QJsonArray&), const List& list) {
        const auto* event = makeEvent(
            signal,
            [this, list] {
                const AudioState state = this->context().audio->state();
                return state.available ? QJsonValue(list(state, true)) : QJsonValue();
            },
            std::function([this, list] {
                const AudioState state = this->context().audio->state();
                return state.available ? list(state, false) : QJsonArray();
            }));
        connect(this->context().audio, &AudioControl::changed, event, &QueryEvent::schedule);
    };
    for (const auto& [signal, kind] : {std::pair(&AudioIpcTarget::outputsChanged, Kind::Output),
                                       std::pair(&AudioIpcTarget::inputsChanged, Kind::Input)}) {
        follow(signal, [kind](const AudioState& state, bool withNames) {
            return deviceList(state, kind, withNames);
        });
    }
    follow(&AudioIpcTarget::streamsChanged, &streamList);
}

void AudioIpcTarget::sendChanges()
{
    const QJsonObject now = defaults(context().audio->state(), false);
    if (now != m_sent) {
        m_sent = now;
        Q_EMIT changed(now);
        if (router()) {
            router()->broadcastEvent(name(), QStringLiteral("changed"), {now});
        }
    }
}

bool AudioIpcTarget::serviceMissing(const AudioState& state)
{
    if (state.available) {
        return false;
    }
    fail(PhosphorIpc::ErrorCode::Unavailable, QStringLiteral("The audio service does not answer."));
    return true;
}

bool AudioIpcTarget::volumeMissing(const std::optional<int>& volume)
{
    if (volume) {
        return false;
    }
    fail(PhosphorIpc::ErrorCode::Unavailable, QStringLiteral("The audio service has not told the volume yet."));
    return true;
}

QJsonObject AudioIpcTarget::status() const
{
    const AudioState state = context().audio->state();
    QJsonObject result = defaults(state, true);
    result.insert(QStringLiteral("available"), state.available);
    return result;
}

QJsonArray AudioIpcTarget::devices(Kind kind)
{
    const AudioState state = context().audio->state();
    return serviceMissing(state) ? QJsonArray() : deviceList(state, kind, true);
}

QJsonArray AudioIpcTarget::outputs()
{
    return devices(Kind::Output);
}

QJsonArray AudioIpcTarget::inputs()
{
    return devices(Kind::Input);
}

QJsonArray AudioIpcTarget::streams()
{
    const AudioState state = context().audio->state();
    return serviceMissing(state) ? QJsonArray() : streamList(state, true);
}

QJsonObject AudioIpcTarget::changeDefault(Kind kind, Part part, bool showOsd,
                                          const std::function<void(const AudioDevice&)>& change)
{
    const auto read = [this, kind] {
        const AudioState state = context().audio->state();
        return levels(kind == Kind::Output ? state.outputs : state.inputs,
                      kind == Kind::Output ? state.outputId : state.inputId, true);
    };
    const AudioState before = context().audio->state();
    if (serviceMissing(before)) {
        return {};
    }
    const QList<AudioDevice>& devices = kind == Kind::Output ? before.outputs : before.inputs;
    const auto device =
        std::ranges::find(devices, kind == Kind::Output ? before.outputId : before.inputId, &AudioDevice::id);
    if (device == devices.cend()) {
        fail(ShellErrorCode::NoDevice,
             kind == Kind::Output ? QStringLiteral("There is no output.") : QStringLiteral("There is no input."));
        return {};
    }
    // The service tells the volume and the mute state together.
    if (volumeMissing(device->volume)) {
        return {};
    }
    change(*device);
    const QJsonObject after = read().toObject();
    if (showOsd) {
        // It does not show while a panel is open or the session is locked. The
        // change is made, so that is no error.
        // The microphone has a display for its level and one for on and off.
        const bool isSwitch = kind == Kind::Input && part == Part::Muted;
        const QString osdKind = kind == Kind::Output ? QStringLiteral("volume")
            : isSwitch                               ? QStringLiteral("mic")
                                                     : QStringLiteral("micLevel");
        context().osd->show(osdKind, isSwitch ? 1 : after.value(QStringLiteral("volume")).toInt(),
                            after.value(QStringLiteral("muted")).toBool());
    }
    return after;
}

QJsonObject AudioIpcTarget::changeLevel(Kind kind, int delta, bool showOsd)
{
    return changeDefault(kind, Part::Level, showOsd, [&](const AudioDevice& device) {
        // An amplified volume is more than 100, and a step up must not lower it.
        const int volume = std::clamp(*device.volume + delta, 0, std::max(100, delta >= 0 ? *device.volume : 0));
        if (volume != *device.volume) {
            context().audio->setVolume(kind, device.id, volume);
        }
    });
}

QJsonObject AudioIpcTarget::setVolume(int percent, bool showOsd)
{
    if (!acceptArgument(QLatin1StringView("setVolume"), QLatin1StringView("percent"), percent)) {
        return {};
    }
    return changeDefault(Kind::Output, Part::Level, showOsd, [&](const AudioDevice& device) {
        context().audio->setVolume(Kind::Output, device.id, percent);
    });
}

QJsonObject AudioIpcTarget::changeVolume(int delta, bool showOsd)
{
    return acceptArgument(QLatin1StringView("changeVolume"), QLatin1StringView("delta"), delta)
        ? changeLevel(Kind::Output, delta, showOsd)
        : QJsonObject();
}

QJsonObject AudioIpcTarget::setMuted(bool muted, bool showOsd)
{
    return changeDefault(Kind::Output, Part::Muted, showOsd, [&](const AudioDevice& device) {
        context().audio->setMuted(Kind::Output, device.id, muted);
    });
}

QJsonObject AudioIpcTarget::toggleMuted(bool showOsd)
{
    return changeDefault(Kind::Output, Part::Muted, showOsd, [&](const AudioDevice& device) {
        context().audio->setMuted(Kind::Output, device.id, !device.muted);
    });
}

QJsonObject AudioIpcTarget::setInputVolume(int percent, bool showOsd)
{
    if (!acceptArgument(QLatin1StringView("setInputVolume"), QLatin1StringView("percent"), percent)) {
        return {};
    }
    return changeDefault(Kind::Input, Part::Level, showOsd, [&](const AudioDevice& device) {
        context().audio->setVolume(Kind::Input, device.id, percent);
    });
}

QJsonObject AudioIpcTarget::changeInputVolume(int delta, bool showOsd)
{
    return acceptArgument(QLatin1StringView("changeInputVolume"), QLatin1StringView("delta"), delta)
        ? changeLevel(Kind::Input, delta, showOsd)
        : QJsonObject();
}

QJsonObject AudioIpcTarget::setInputMuted(bool muted, bool showOsd)
{
    return changeDefault(Kind::Input, Part::Muted, showOsd, [&](const AudioDevice& device) {
        context().audio->setMuted(Kind::Input, device.id, muted);
    });
}

QJsonObject AudioIpcTarget::toggleInputMuted(bool showOsd)
{
    return changeDefault(Kind::Input, Part::Muted, showOsd, [&](const AudioDevice& device) {
        context().audio->setMuted(Kind::Input, device.id, !device.muted);
    });
}

QJsonObject AudioIpcTarget::chooseDefault(Kind kind, const QString& id)
{
    const AudioState state = context().audio->state();
    if (serviceMissing(state)) {
        return {};
    }
    if (id.isEmpty()
        || !std::ranges::contains(kind == Kind::Output ? state.outputs : state.inputs, id, &AudioDevice::id)) {
        fail(ShellErrorCode::NoDevice, QStringLiteral("No device has the ID \"%1\".").arg(id),
             {{QString::fromLatin1(PhosphorIpc::ErrorDetail::Argument), QStringLiteral("id")}});
        return {};
    }
    context().audio->setDefault(kind, id);
    const AudioState after = context().audio->state();
    return levels(kind == Kind::Output ? after.outputs : after.inputs, id, true).toObject();
}

QJsonObject AudioIpcTarget::setOutput(const QString& id)
{
    return chooseDefault(Kind::Output, id);
}

QJsonObject AudioIpcTarget::setInput(const QString& id)
{
    return chooseDefault(Kind::Input, id);
}

QJsonObject AudioIpcTarget::changeStream(const QString& id, const std::function<void(const AudioStream&)>& change)
{
    const AudioState before = context().audio->state();
    if (serviceMissing(before)) {
        return {};
    }
    const auto stream = std::ranges::find(before.streams, id, &AudioStream::id);
    if (stream == before.streams.cend()) {
        fail(ShellErrorCode::NoStream, QStringLiteral("No stream has the ID \"%1\".").arg(id),
             {{QString::fromLatin1(PhosphorIpc::ErrorDetail::Argument), QStringLiteral("streamId")}});
        return {};
    }
    change(*stream);
    const AudioState after = context().audio->state();
    const auto now = std::ranges::find(after.streams, id, &AudioStream::id);
    return streamObject(now == after.streams.cend() ? *stream : *now);
}

QJsonObject AudioIpcTarget::setStreamVolume(const QString& streamId, int percent)
{
    if (!acceptArgument(QLatin1StringView("setStreamVolume"), QLatin1StringView("percent"), percent)) {
        return {};
    }
    return changeStream(streamId, [&](const AudioStream& stream) {
        if (!volumeMissing(stream.volume)) {
            context().audio->setVolume(Kind::Stream, stream.id, percent);
        }
    });
}

QJsonObject AudioIpcTarget::setStreamMuted(const QString& streamId, bool muted)
{
    return changeStream(streamId, [&](const AudioStream& stream) {
        if (!volumeMissing(stream.volume)) {
            context().audio->setMuted(Kind::Stream, stream.id, muted);
        }
    });
}

QJsonObject AudioIpcTarget::setStreamOutput(const QString& streamId, const QString& outputId)
{
    const AudioState state = context().audio->state();
    if (state.available && !outputId.isEmpty() && !std::ranges::contains(state.outputs, outputId, &AudioDevice::id)) {
        fail(ShellErrorCode::NoDevice, QStringLiteral("No output has the ID \"%1\".").arg(outputId),
             {{QString::fromLatin1(PhosphorIpc::ErrorDetail::Argument), QStringLiteral("outputId")}});
        return {};
    }
    return changeStream(streamId, [&](const AudioStream& stream) {
        if (!stream.canMove) {
            fail(PhosphorIpc::ErrorCode::NotSupported, QStringLiteral("The app does not let its sound move."));
            return;
        }
        if (!context().audio->setStreamOutput(stream.id, outputId)) {
            fail(PhosphorIpc::ErrorCode::Unavailable, QStringLiteral("The sound of the app cannot move now."));
        }
    });
}

} // namespace PhosphorShellApp
