// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

#include "PolkitController.h"
#include "PhosphorShellI18n.h"

#include <PhosphorLayer/IScreenProvider.h>
#include <PhosphorWayland/ForeignToplevel.h>

#include <QFile>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QQmlEngine>
#include <QSet>

Q_LOGGING_CATEGORY(lcPolkitController, "phosphorshell.polkit")

namespace PhosphorShellApp {

using PhosphorServicePolkit::AuthRequest;
using PhosphorServicePolkit::PolkitAgent;

namespace {

[[nodiscard]] bool isGenericWrapperProcess(const QString& name)
{
    static const QSet<QString> wrappers{
        QStringLiteral("pkexec"),
        QStringLiteral("sudo"),
        QStringLiteral("su"),
        QStringLiteral("doas"),
        QStringLiteral("polkit-agent-helper-1"),
        QStringLiteral("sh"),
        QStringLiteral("bash"),
        QStringLiteral("zsh"),
        QStringLiteral("dash"),
        QStringLiteral("fish"),
        QStringLiteral("env"),
        QStringLiteral("systemd"),
        QStringLiteral("dbus-daemon"),
        QStringLiteral("dbus-broker"),
        QStringLiteral("init"),
    };
    return wrappers.contains(name.trimmed().toLower());
}

[[nodiscard]] QString stripDesktopSuffix(QString value)
{
    value = value.trimmed();
    static constexpr QLatin1String kDesktop(".desktop");
    if (value.endsWith(kDesktop, Qt::CaseInsensitive)) {
        value.chop(kDesktop.size());
    }
    return value;
}

[[nodiscard]] bool appIdMatchesCandidate(const QString& rawAppId, const QString& rawCandidate)
{
    const QString appId = stripDesktopSuffix(rawAppId);
    const QString candidate = stripDesktopSuffix(rawCandidate);
    if (appId.isEmpty() || candidate.isEmpty()) {
        return false;
    }
    if (appId.compare(candidate, Qt::CaseInsensitive) == 0) {
        return true;
    }
    if (appId.size() > candidate.size() && appId.endsWith(candidate, Qt::CaseInsensitive)
        && appId[appId.size() - candidate.size() - 1] == QLatin1Char('.')) {
        return true;
    }
    return false;
}

[[nodiscard]] QString extractOutputName(const QVariantMap& entry)
{
    const QString single = entry.value(QLatin1String("output")).toString().trimmed();
    if (!single.isEmpty()) {
        return single;
    }
    const QStringList outputs = entry.value(QLatin1String("outputs")).toStringList();
    for (const QString& out : outputs) {
        if (!out.trimmed().isEmpty()) {
            return out.trimmed();
        }
    }
    const QVariantList outList = entry.value(QLatin1String("outputs")).toList();
    for (const QVariant& item : outList) {
        const QString out = item.toString().trimmed();
        if (!out.isEmpty()) {
            return out;
        }
    }
    return {};
}

[[nodiscard]] QString extractWindowId(const QVariantMap& entry)
{
    const QString stableId = entry.value(QLatin1String("stableId")).toString().trimmed();
    if (!stableId.isEmpty()) {
        return stableId;
    }
    const QString windowId = entry.value(QLatin1String("windowId")).toString().trimmed();
    if (!windowId.isEmpty()) {
        return windowId;
    }
    return entry.value(QLatin1String("id")).toString().trimmed();
}

[[nodiscard]] bool isWindowFocused(const QVariantMap& entry)
{
    return entry.value(QLatin1String("focused")).toBool() || entry.value(QLatin1String("activated")).toBool();
}

[[nodiscard]] QRect extractWindowRect(const QVariantMap& entry)
{
    const int w = entry.value(QLatin1String("width")).toInt();
    const int h = entry.value(QLatin1String("height")).toInt();
    if (w <= 0 || h <= 0) {
        return {};
    }
    return QRect(entry.value(QLatin1String("x")).toInt(), entry.value(QLatin1String("y")).toInt(), w, h);
}

[[nodiscard]] QVariantMap buildMatchResult(const QVariantMap& entry, bool includeWindowId = true)
{
    QVariantMap out;
    if (includeWindowId) {
        const QString winId = extractWindowId(entry);
        if (!winId.isEmpty()) {
            out.insert(QStringLiteral("windowId"), winId);
        }
        const QRect rect = extractWindowRect(entry);
        if (rect.isValid()) {
            out.insert(QStringLiteral("anchorRect"), rect);
        }
    }
    const QString screen = extractOutputName(entry);
    if (!screen.isEmpty()) {
        out.insert(QStringLiteral("screenName"), screen);
    }
    return out;
}

[[nodiscard]] QVariantList normalizeToplevelEntries(const QVariantList& raw)
{
    QVariantList out;
    out.reserve(raw.size());
    for (const QVariant& item : raw) {
        if (auto* tl = qobject_cast<PhosphorWayland::ForeignToplevel*>(item.value<QObject*>())) {
            if (tl->isClosed()) {
                continue;
            }
            QStringList outputs;
            const QList<QScreen*> screens = tl->outputs();
            outputs.reserve(screens.size());
            for (QScreen* screen : screens) {
                if (screen && !screen->name().isEmpty()) {
                    outputs.append(screen->name());
                }
            }
            out.append(QVariantMap{
                {QStringLiteral("appId"), tl->appId()},
                {QStringLiteral("outputs"), outputs},
                {QStringLiteral("activated"), tl->isActivated()},
            });
            continue;
        }
        const QVariantMap entry = item.toMap();
        if (!entry.isEmpty() && !entry.value(QLatin1String("closed")).toBool()) {
            out.append(entry);
        }
    }
    return out;
}

} // namespace

PolkitController::PolkitController(PhosphorLayer::IScreenProvider* screens, QObject* parent)
    : QObject(parent)
    , m_screens(screens)
{
    connect(&m_agent, &PolkitAgent::registeredChanged, this, &PolkitController::registeredChanged);
    connect(&m_agent, &PolkitAgent::stateChanged, this, &PolkitController::stateChanged);
    connect(&m_agent, &PolkitAgent::promptRequested, this, &PolkitController::promptRequested);
    connect(&m_agent, &PolkitAgent::authenticationInfo, this, &PolkitController::setInfo);

    // A new request: start its PAM conversation at once, as the user
    // (identity 0), so the prompt appears with the field ready. The
    // prompt is a property change the dialog binds; the conversation is
    // an action the dialog should not have to take.
    connect(&m_agent, &PolkitAgent::authenticationRequested, this, [this](AuthRequest* request) {
        if (request != m_agent.activeRequest())
            return;
        qCInfo(lcPolkitController) << "authentication requested for" << request->actionId() << "by pid"
                                   << pidFromDetails(request->details());
        m_agent.authenticate();
    });
    connect(&m_agent, &PolkitAgent::activeRequestChanged, this, [this] {
        auto* request = m_agent.activeRequest();
        if (m_currentRequest == request)
            return;
        m_currentRequest = request;
        setPlacement({}, {});
        if (request) {
            setLastError({});
            setInfo({});
        }
        Q_EMIT activeRequestChanged();
    });
    connect(&m_agent, &PolkitAgent::authenticationError, this, [this](const QString& text) {
        setLastError(!text.isEmpty() ? text
                         : m_agent.phase() == PolkitAgent::Phase::Unavailable
                         ? PhosphorI18n::tr("Authentication is unavailable. Try again or cancel this request.")
                         : PhosphorI18n::tr("Authentication failed."));
    });
    connect(&m_agent, &PolkitAgent::authenticationCompleted, this, [](bool gained) {
        qCInfo(lcPolkitController) << "authentication" << (gained ? "granted" : "denied");
    });
}

PolkitController::~PolkitController() = default;

bool PolkitController::registerAgent()
{
    if (m_agent.registerAgent()) {
        qCInfo(lcPolkitController) << "registered as the session's PolicyKit agent";
        return true;
    }
    qCWarning(lcPolkitController) << "not the session's PolicyKit agent (another agent holds the session); "
                                     "the polkit prompt stays inert";
    return false;
}

bool PolkitController::isRegistered() const
{
    return m_agent.registered();
}

AuthRequest* PolkitController::activeRequest() const
{
    return m_agent.activeRequest();
}

qint64 PolkitController::requesterPid() const
{
    AuthRequest* request = m_agent.activeRequest();
    return request ? pidFromDetails(request->details()) : 0;
}

QString PolkitController::requesterName() const
{
    const QString process = processName(requesterPid());
    if (!process.isEmpty())
        return process;
    if (auto* request = activeRequest()) {
        const QString supplied = request->details().value(QLatin1String("application-name")).toString().trimmed();
        if (!supplied.isEmpty())
            return supplied;
    }
    return QFileInfo(requesterProgram()).fileName();
}

QString PolkitController::requesterProgram() const
{
    if (auto* request = activeRequest()) {
        const QString supplied = request->details().value(QLatin1String("program")).toString().trimmed();
        if (!supplied.isEmpty())
            return supplied;
    }
    const qint64 pid = requesterPid();
    return pid > 0 ? QFileInfo(QStringLiteral("/proc/%1/exe").arg(pid)).symLinkTarget() : QString();
}

QString PolkitController::requesterResource() const
{
    if (auto* request = activeRequest()) {
        const auto details = request->details();
        for (const char* key : {"file", "filename", "path"}) {
            const QString resource = details.value(QLatin1String(key)).toString().trimmed();
            if (!resource.isEmpty())
                return resource;
        }
    }
    return {};
}

QString PolkitController::lastError() const
{
    return m_lastError;
}

QString PolkitController::info() const
{
    return m_info;
}
bool PolkitController::inputReady() const
{
    return m_agent.inputReady();
}
bool PolkitController::busy() const
{
    return m_agent.busy();
}
bool PolkitController::canRetry() const
{
    return m_agent.canRetry();
}

QString PolkitController::phase() const
{
    switch (m_agent.phase()) {
    case PolkitAgent::Phase::Idle:
        return QStringLiteral("idle");
    case PolkitAgent::Phase::Starting:
        return QStringLiteral("starting");
    case PolkitAgent::Phase::Prompt:
        return QStringLiteral("prompt");
    case PolkitAgent::Phase::Checking:
        return QStringLiteral("checking");
    case PolkitAgent::Phase::Unavailable:
        return QStringLiteral("unavailable");
    case PolkitAgent::Phase::Failed:
        return QStringLiteral("failed");
    case PolkitAgent::Phase::Success:
        return QStringLiteral("success");
    case PolkitAgent::Phase::Cancelled:
        return QStringLiteral("cancelled");
    }
    return QStringLiteral("idle");
}

QString PolkitController::promptScreen() const
{
    return m_promptScreen;
}

QRect PolkitController::anchorRect() const
{
    return m_anchorRect;
}

void PolkitController::respond(const QString& response)
{
    if (!m_agent.inputReady())
        return;
    setLastError({});
    setInfo({});
    m_agent.respond(response);
}

void PolkitController::selectIdentity(int index)
{
    auto* request = activeRequest();
    if (!request || index < 0 || index >= request->identities().size() || index == request->selectedIdentity())
        return;
    setLastError({});
    setInfo({});
    m_agent.selectIdentity(index);
}

void PolkitController::retry()
{
    if (!m_agent.canRetry())
        return;
    setLastError({});
    setInfo({});
    m_agent.retry();
}

void PolkitController::clearError()
{
    setLastError({});
}

void PolkitController::cancel()
{
    m_agent.cancel();
}

void PolkitController::setPlacement(const QString& screenName, const QRect& anchorRect)
{
    if (m_promptScreen == screenName && m_anchorRect == anchorRect) {
        return;
    }
    m_promptScreen = screenName;
    m_anchorRect = anchorRect;
    Q_EMIT placementChanged();
}

QStringList PolkitController::screenNames() const
{
    QStringList names;
    if (!m_screens) {
        return names;
    }
    const QList<QScreen*> screens = m_screens->screens();
    for (QScreen* screen : screens) {
        if (screen) {
            names.append(screen->name());
        }
    }
    return names;
}

QScreen* PolkitController::screenNamed(const QString& name) const
{
    if (!m_screens) {
        return nullptr;
    }
    QScreen* found = nullptr;
    if (!name.isEmpty()) {
        const QList<QScreen*> screens = m_screens->screens();
        for (QScreen* screen : screens) {
            if (screen && screen->name() == name) {
                found = screen;
                break;
            }
        }
    }
    if (!found) {
        found = m_screens->primary();
    }
    if (found) {
        // The screen belongs to Qt. Without this the JS wrapper's
        // collection deletes the live QScreen.
        QQmlEngine::setObjectOwnership(found, QQmlEngine::CppOwnership);
    }
    return found;
}

qint64 PolkitController::pidFromDetails(const QVariantMap& details)
{
    for (const char* key : {"polkit.subject-pid", "polkit.caller-pid"}) {
        bool ok = false;
        const qint64 pid = details.value(QLatin1String(key)).toString().toLongLong(&ok);
        if (ok && pid > 0) {
            return pid;
        }
    }
    return 0;
}

QString PolkitController::processName(qint64 pid)
{
    if (pid <= 0) {
        return {};
    }
    QFile comm(QStringLiteral("/proc/%1/comm").arg(pid));
    if (!comm.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QString::fromUtf8(comm.readLine()).trimmed();
}

PolkitController::ProcessInfo PolkitController::readProcessInfo(qint64 pid)
{
    ProcessInfo info;
    if (pid <= 0) {
        return info;
    }
    info.pid = pid;
    info.comm = processName(pid);

    QString exeTarget = QFileInfo(QStringLiteral("/proc/%1/exe").arg(pid)).symLinkTarget();
    static constexpr QLatin1String kDeletedSuffix(" (deleted)");
    if (exeTarget.endsWith(kDeletedSuffix)) {
        exeTarget.chop(kDeletedSuffix.size());
    }
    if (!exeTarget.isEmpty()) {
        info.exeName = QFileInfo(exeTarget).fileName();
    }

    QFile statFile(QStringLiteral("/proc/%1/stat").arg(pid));
    if (statFile.open(QIODevice::ReadOnly)) {
        const QByteArray raw = statFile.readAll();
        // `/proc/<pid>/stat` wraps comm in parentheses and comm itself may contain ')' or spaces.
        const qsizetype closeParen = raw.lastIndexOf(')');
        if (closeParen >= 0 && closeParen + 2 < raw.size()) {
            const QList<QByteArray> fields = raw.mid(closeParen + 2).trimmed().split(' ');
            // Field 0 after ") " is process state; field 1 is ppid.
            if (fields.size() >= 2) {
                bool ok = false;
                const qint64 ppid = fields[1].toLongLong(&ok);
                if (ok && ppid > 0) {
                    info.ppid = ppid;
                }
            }
        }
    }
    return info;
}

QVariantMap PolkitController::findWindowByPid(qint64 pid, const QVariantList& compositorWindows,
                                              const QVariantList& toplevelWindows) const
{
    QStringList hints;
    if (pid == 0 || pid == requesterPid()) {
        const QString prog = QFileInfo(requesterProgram()).fileName();
        if (!prog.isEmpty()) {
            hints.append(prog);
        }
        if (auto* request = activeRequest()) {
            const QString appName = request->details().value(QLatin1String("application-name")).toString().trimmed();
            if (!appName.isEmpty() && !hints.contains(appName)) {
                hints.append(appName);
            }
        }
    }
    QVariantMap match = resolveWindowForPid(pid, hints, compositorWindows, normalizeToplevelEntries(toplevelWindows));
    if (match.contains(QLatin1String("anchorRect"))) {
        const QString screenName = match.value(QLatin1String("screenName")).toString();
        QScreen* exactScreen = nullptr;
        if (m_screens && !screenName.isEmpty()) {
            const QList<QScreen*> screens = m_screens->screens();
            for (QScreen* screen : screens) {
                if (screen && screen->name() == screenName) {
                    exactScreen = screen;
                    break;
                }
            }
        }
        if (exactScreen) {
            const QRect globalRect = match.value(QLatin1String("anchorRect")).toRect();
            match.insert(QStringLiteral("anchorRect"), globalRect.translated(-exactScreen->geometry().topLeft()));
        } else {
            match.remove(QStringLiteral("anchorRect"));
        }
    }
    return match;
}

QVariantMap PolkitController::resolveWindowForPid(qint64 pid, const QStringList& extraAppHints,
                                                  const QVariantList& compositorWindows,
                                                  const QVariantList& toplevelWindows, const ProcessInfoReader& reader)
{
    const ProcessInfoReader readFn = reader ? reader : &PolkitController::readProcessInfo;

    QList<qint64> ancestorPids;
    QStringList appCandidates;
    auto addCandidate = [&appCandidates](const QString& raw) {
        const QString trimmed = raw.trimmed();
        if (trimmed.isEmpty() || isGenericWrapperProcess(trimmed)) {
            return;
        }
        if (!appCandidates.contains(trimmed, Qt::CaseInsensitive)) {
            appCandidates.append(trimmed);
        }
    };

    if (pid > 0) {
        QSet<qint64> visited;
        qint64 cursor = pid;
        constexpr int kMaxAncestryDepth = 8;
        for (int depth = 0; depth < kMaxAncestryDepth && cursor > 1 && !visited.contains(cursor); ++depth) {
            visited.insert(cursor);
            ancestorPids.append(cursor);
            const ProcessInfo info = readFn(cursor);
            addCandidate(info.exeName);
            addCandidate(info.comm);
            cursor = info.ppid;
        }
    }
    for (const QString& hint : extraAppHints) {
        addCandidate(hint);
    }

    // 1. Direct PID or ancestor PID match across compositor windows then foreign toplevels.
    auto findByPidInList = [&ancestorPids](const QVariantList& list) -> QVariantMap {
        for (const qint64 targetPid : ancestorPids) {
            QVariantMap firstMatch;
            for (const QVariant& item : list) {
                const QVariantMap entry = item.toMap();
                if (entry.value(QLatin1String("closed")).toBool()) {
                    continue;
                }
                bool ok = false;
                const qint64 entryPid = entry.value(QLatin1String("pid")).toLongLong(&ok);
                if (!ok || entryPid != targetPid) {
                    continue;
                }
                const QVariantMap result = buildMatchResult(entry);
                if (result.isEmpty()) {
                    continue;
                }
                if (isWindowFocused(entry) && result.contains(QLatin1String("screenName"))) {
                    return result;
                }
                if (firstMatch.isEmpty()
                    || (!firstMatch.contains(QLatin1String("screenName"))
                        && result.contains(QLatin1String("screenName")))) {
                    firstMatch = result;
                }
            }
            if (!firstMatch.isEmpty()) {
                return firstMatch;
            }
        }
        return {};
    };

    if (const QVariantMap byPid = findByPidInList(compositorWindows); !byPid.isEmpty()) {
        return byPid;
    }
    if (const QVariantMap byPid = findByPidInList(toplevelWindows); !byPid.isEmpty()) {
        return byPid;
    }

    // 2. Application ID match from requester/ancestor process identity.
    auto findByAppInList = [&appCandidates](const QVariantList& list) -> QVariantMap {
        for (const QString& candidate : appCandidates) {
            QVariantMap firstMatch;
            for (const QVariant& item : list) {
                const QVariantMap entry = item.toMap();
                if (entry.value(QLatin1String("closed")).toBool()) {
                    continue;
                }
                const QString appId = entry.value(QLatin1String("appId")).toString();
                if (!appIdMatchesCandidate(appId, candidate)) {
                    continue;
                }
                const QVariantMap result = buildMatchResult(entry);
                if (result.isEmpty()) {
                    continue;
                }
                if (isWindowFocused(entry) && result.contains(QLatin1String("screenName"))) {
                    return result;
                }
                if (firstMatch.isEmpty()
                    || (!firstMatch.contains(QLatin1String("screenName"))
                        && result.contains(QLatin1String("screenName")))) {
                    firstMatch = result;
                }
            }
            if (!firstMatch.isEmpty()) {
                return firstMatch;
            }
        }
        return {};
    };

    if (const QVariantMap byApp = findByAppInList(compositorWindows); !byApp.isEmpty()) {
        return byApp;
    }
    if (const QVariantMap byApp = findByAppInList(toplevelWindows); !byApp.isEmpty()) {
        return byApp;
    }

    // 3. Fall back to the output of the currently focused window.
    auto findFocusedOutput = [](const QVariantList& list) -> QVariantMap {
        for (const QVariant& item : list) {
            const QVariantMap entry = item.toMap();
            if (entry.value(QLatin1String("closed")).toBool()) {
                continue;
            }
            if (isWindowFocused(entry) && !extractOutputName(entry).isEmpty()) {
                return buildMatchResult(entry, /*includeWindowId=*/false);
            }
        }
        return {};
    };

    if (const QVariantMap focused = findFocusedOutput(compositorWindows); !focused.isEmpty()) {
        return focused;
    }
    return findFocusedOutput(toplevelWindows);
}

void PolkitController::setLastError(const QString& error)
{
    if (m_lastError == error) {
        return;
    }
    m_lastError = error;
    Q_EMIT lastErrorChanged();
}

void PolkitController::setInfo(const QString& info)
{
    if (m_info == info)
        return;
    m_info = info;
    Q_EMIT infoChanged();
}

} // namespace PhosphorShellApp
