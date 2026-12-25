// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "AudioControl.h"

#include <PhosphorServicePipeWire/PipeWireConnection.h>
#include <PhosphorServicePipeWire/PipeWireHost.h>
#include <PhosphorServicePipeWire/PwNode.h>

#include <QTimer>

#include <algorithm>
#include <cmath>
#include <utility>

namespace PhosphorShellApp {

using PhosphorServicePipeWire::PipeWireConnection;
using PhosphorServicePipeWire::PipeWireHost;
using PhosphorServicePipeWire::PwNode;

namespace {

// After this time, a request that PipeWire did not carry out is dropped.
constexpr int kRequestTimeMs = 2000;

QLatin1StringView mediaClass(AudioControl::Kind kind)
{
    switch (kind) {
    case AudioControl::Kind::Output:
        return QLatin1StringView("Audio/Sink");
    case AudioControl::Kind::Input:
        return QLatin1StringView("Audio/Source");
    case AudioControl::Kind::Stream:
        break;
    }
    return QLatin1StringView("Stream/Output/Audio");
}

// A device keeps its name over a restart. A stream has only its number.
QString idOf(AudioControl::Kind kind, const PwNode* node)
{
    return kind == AudioControl::Kind::Stream ? QString::number(node->id()) : node->name();
}

QString nameOf(const PwNode* node)
{
    return !node->description().isEmpty() ? node->description() : !node->nick().isEmpty() ? node->nick() : node->name();
}

std::optional<int> percentOf(const PwNode* node)
{
    // The volume comes after the node, and some nodes have none.
    if (node->volumes().isEmpty()) {
        return std::nullopt;
    }
    // PipeWire can amplify, so this can be more than 100.
    const qreal level = node->volumeLevel();
    return std::isfinite(level) ? std::max(0, qRound(std::min(level, 100.0) * 100)) : 0;
}

} // namespace

AudioControl::AudioControl(QObject* parent)
    : QObject(parent)
{
}

AudioControl::~AudioControl() = default;

PipeWireAudioControl::PipeWireAudioControl(QObject* parent)
    : AudioControl(parent)
{
}

PipeWireAudioControl::~PipeWireAudioControl() = default;

void PipeWireAudioControl::setHost(PipeWireHost* host)
{
    if (m_host == host) {
        return;
    }
    if (m_host) {
        m_host->disconnect(this);
        m_host->connection()->disconnect(this);
        const auto nodes = m_host->connection()->nodes();
        for (auto* node : nodes) {
            node->disconnect(this);
        }
    }
    m_host = host;
    if (host) {
        connect(host, &PipeWireHost::connectedChanged, this, &PipeWireAudioControl::forgetRequests);
        connect(host, &QObject::destroyed, this, &PipeWireAudioControl::forgetRequests);
        connect(host, &PipeWireHost::defaultSinkChanged, this, [this] {
            const auto* sink = m_host ? m_host->defaultSink() : nullptr;
            m_requestedOutput.arrived(sink ? sink->name() : QString());
            Q_EMIT changed();
        });
        connect(host, &PipeWireHost::defaultSourceChanged, this, [this] {
            const auto* source = m_host ? m_host->defaultSource() : nullptr;
            m_requestedInput.arrived(source ? source->name() : QString());
            Q_EMIT changed();
        });
        connect(host, &PipeWireHost::nodeAdded, this, [this](PwNode* node) {
            watch(node);
            Q_EMIT changed();
        });
        connect(host, &PipeWireHost::nodeRemoved, this, [this](PwNode* node) {
            m_requests.remove(node->id());
            // What was asked to move there does not arrive.
            m_requestedOutput.remove(node->name());
            m_requestedInput.remove(node->name());
            for (Request& request : m_requests) {
                request.outputId.remove(node->name());
            }
            Q_EMIT changed();
        });
        // It does not say what failed: a default device or the output of a
        // stream.
        connect(host->connection(), &PipeWireConnection::operationFailed, this, [this] {
            if (std::exchange(m_failureHandled, false)) {
                return;
            }
            m_requestedOutput = {};
            m_requestedInput = {};
            for (Request& request : m_requests) {
                request.outputId = {};
            }
            Q_EMIT changed();
        });
        const auto nodes = host->connection()->nodes();
        for (auto* node : nodes) {
            watch(node);
        }
    }
    forgetRequests();
}

AudioState PipeWireAudioControl::state() const
{
    AudioState state;
    if (!m_host || !m_host->isConnected()) {
        return state;
    }
    state.available = true;
    const auto nodes = m_host->connection()->nodes();
    for (const auto* node : nodes) {
        const Request request = m_requests.value(node->id());
        const std::optional<int> volume = request.volume.latest(percentOf(node));
        const bool muted = request.muted.latest(node->muted());
        if (node->mediaClass() == mediaClass(Kind::Stream)) {
            state.streams.append({.id = idOf(Kind::Stream, node),
                                  .app = node->applicationName(),
                                  .title = node->mediaName(),
                                  .volume = volume,
                                  .muted = muted,
                                  .outputId = request.outputId.latest(streamOutput(node)),
                                  .canMove = node->canMove()});
            continue;
        }
        const bool isOutput = node->mediaClass() == mediaClass(Kind::Output);
        if ((!isOutput && node->mediaClass() != mediaClass(Kind::Input)) || node->name().isEmpty()) {
            continue;
        }
        (isOutput ? state.outputs : state.inputs)
            .append({.id = node->name(), .name = nameOf(node), .volume = volume, .muted = muted});
    }
    const auto* sink = m_host->defaultSink();
    const auto* source = m_host->defaultSource();
    state.outputId = m_requestedOutput.latest(sink ? sink->name() : QString());
    state.inputId = m_requestedInput.latest(source ? source->name() : QString());
    return state;
}

PwNode* PipeWireAudioControl::node(Kind kind, const QString& id) const
{
    if (!m_host || !m_host->isConnected() || id.isEmpty()) {
        return nullptr;
    }
    const auto nodes = m_host->connection()->nodes();
    const auto found = std::ranges::find_if(nodes, [&](const PwNode* node) {
        return node->mediaClass() == mediaClass(kind) && idOf(kind, node) == id;
    });
    return found == nodes.cend() ? nullptr : *found;
}

QString PipeWireAudioControl::streamOutput(const PwNode* stream) const
{
    const QString target = stream->targetName();
    if (target.isEmpty() || target == QLatin1StringView("-1")) {
        return {};
    }
    // The target is a name or a serial number.
    const auto nodes = m_host->connection()->nodes();
    const auto found = std::ranges::find_if(nodes, [&target](const PwNode* node) {
        return node->mediaClass() == mediaClass(Kind::Output) && (node->name() == target || node->serial() == target);
    });
    return found == nodes.cend() ? QString() : (*found)->name();
}

void PipeWireAudioControl::setVolume(Kind kind, const QString& id, int percent)
{
    if (auto* target = node(kind, id)) {
        const bool waits = m_requests[target->id()].volume.add(percent, percentOf(target), ++m_ticket);
        target->setVolumeLevel(percent / 100.0);
        if (waits) {
            requested(m_ticket);
        }
    }
}

void PipeWireAudioControl::setMuted(Kind kind, const QString& id, bool muted)
{
    if (auto* target = node(kind, id)) {
        const bool waits = m_requests[target->id()].muted.add(muted, target->muted(), ++m_ticket);
        target->setMuted(muted);
        if (waits) {
            requested(m_ticket);
        }
    }
}

void PipeWireAudioControl::setDefault(Kind kind, const QString& id)
{
    if (kind == Kind::Stream || !node(kind, id)) {
        return;
    }
    const bool isOutput = kind == Kind::Output;
    const auto* current = isOutput ? m_host->defaultSink() : m_host->defaultSource();
    const bool waits =
        (isOutput ? m_requestedOutput : m_requestedInput).add(id, current ? current->name() : QString(), ++m_ticket);
    isOutput ? m_host->connection()->setDefaultSink(id) : m_host->connection()->setDefaultSource(id);
    if (waits) {
        requested(m_ticket);
    }
}

bool PipeWireAudioControl::setStreamOutput(const QString& id, const QString& outputId)
{
    auto* stream = node(Kind::Stream, id);
    if (!stream) {
        return false;
    }
    // A move that cannot start fails during the call.
    m_failureHandled = true;
    m_host->connection()->setStreamTarget(stream->id(), outputId);
    const bool failed = !std::exchange(m_failureHandled, false);
    if (!failed && m_requests[stream->id()].outputId.add(outputId, streamOutput(stream), ++m_ticket)) {
        requested(m_ticket);
    }
    return !failed;
}

void PipeWireAudioControl::watch(PwNode* node)
{
    const auto update = [this, node] {
        settle(node);
    };
    connect(node, &PwNode::infoChanged, this, update);
    connect(node, &PwNode::propsChanged, this, update);
    connect(node, &PwNode::writeFailed, this, [this, node] {
        // A failed volume or mute state. operationFailed follows for the same
        // one.
        m_failureHandled = true;
        if (const auto found = m_requests.find(node->id()); found != m_requests.end()) {
            found->volume = {};
            found->muted = {};
        }
        Q_EMIT changed();
    });
}

void PipeWireAudioControl::settle(PwNode* node)
{
    if (const auto found = m_requests.find(node->id()); found != m_requests.end()) {
        found->volume.arrived(percentOf(node));
        found->muted.arrived(node->muted());
        found->outputId.arrived(streamOutput(node));
    }
    Q_EMIT changed();
}

void PipeWireAudioControl::requested(quint64 ticket)
{
    QTimer::singleShot(kRequestTimeMs, this, [this, ticket] {
        expire(ticket);
    });
    // The state has the request, so the event does not wait for PipeWire.
    Q_EMIT changed();
}

void PipeWireAudioControl::expire(quint64 ticket)
{
    m_requestedOutput.expire(ticket);
    m_requestedInput.expire(ticket);
    for (Request& request : m_requests) {
        request.volume.expire(ticket);
        request.muted.expire(ticket);
        request.outputId.expire(ticket);
    }
    Q_EMIT changed();
}

void PipeWireAudioControl::forgetRequests()
{
    m_requests.clear();
    m_requestedOutput = {};
    m_requestedInput = {};
    m_failureHandled = false;
    Q_EMIT changed();
}

} // namespace PhosphorShellApp
