// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

// Full includes, not forward declarations: AuthRequest* is a Q_PROPERTY
// type and QScreen* a Q_INVOKABLE return type. moc registers both
// metatypes from this header and Qt's pointer-to-QObject detection needs
// the complete type (the ControlCenterController::screenOf lesson: with
// a bare `class QScreen;` the returned pointer reached QML unwrapped and
// crashed the shell).
#include <PhosphorServicePolkit/AuthRequest.h>
#include <PhosphorServicePolkit/PolkitAgent.h>

#include <QDBusServiceWatcher>
#include <QObject>
#include <QPointer>
#include <QRect>
#include <QScreen>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

#include <chrono>
#include <functional>

namespace PhosphorLayer {
class IScreenProvider;
}

namespace PhosphorShellApp {

// The shell's PolicyKit agent owner, published to QML as the
// PolkitRegistry context property. Owns the one PolkitAgent, registers
// it as the session's agent at startup, and starts the PAM conversation
// for every request as it arrives (a dialog never has to remember to),
// so the prompt in shell.qml only binds `activeRequest`, shows
// `lastError`, and calls respond() / cancel().
//
// It also carries the two facts the prompt's placement needs that live
// outside QML: the requester's pid (from polkit's `polkit.subject-pid` /
// `polkit.caller-pid` details) and its process name, plus the screen
// name and rect shell.qml resolved for the open prompt, which the
// per-screen dim overlays read back. The response text passes straight
// through to the agent and is never stored or logged here.
class PolkitController : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool registered READ isRegistered NOTIFY registeredChanged)
    Q_PROPERTY(PhosphorServicePolkit::AuthRequest* activeRequest READ activeRequest NOTIFY activeRequestChanged)
    Q_PROPERTY(qint64 requesterPid READ requesterPid NOTIFY activeRequestChanged)
    Q_PROPERTY(QString requesterName READ requesterName NOTIFY activeRequestChanged)
    Q_PROPERTY(QString requesterProgram READ requesterProgram NOTIFY activeRequestChanged)
    Q_PROPERTY(QString requesterResource READ requesterResource NOTIFY activeRequestChanged)
    Q_PROPERTY(QString lastError READ lastError NOTIFY lastErrorChanged)
    Q_PROPERTY(QString info READ info NOTIFY infoChanged)
    Q_PROPERTY(QString phase READ phase NOTIFY stateChanged)
    Q_PROPERTY(bool inputReady READ inputReady NOTIFY stateChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY stateChanged)
    Q_PROPERTY(bool canRetry READ canRetry NOTIFY stateChanged)
    Q_PROPERTY(QString promptScreen READ promptScreen NOTIFY placementChanged)
    Q_PROPERTY(QRect anchorRect READ anchorRect NOTIFY placementChanged)

public:
    struct Registration
    {
        /// Empty means the session of this process.
        QString sessionId;
        /// The time to the second try. Each later one waits twice as long, up to 5 minutes.
        std::chrono::milliseconds firstRetry{5000};
    };

    explicit PolkitController(PhosphorLayer::IScreenProvider* screens, QObject* parent = nullptr);
    PolkitController(PhosphorLayer::IScreenProvider* screens, const Registration& registration,
                     QObject* parent = nullptr);
    ~PolkitController() override;

    /// Become the session's agent. Returns at once, and `registered` tells
    /// the success. When polkitd gives no answer or another agent holds the
    /// session, the prompt is inert until a later try works: after a time,
    /// and at once when a new polkitd comes to the bus.
    void registerAgent();
    [[nodiscard]] bool isRegistered() const;

    [[nodiscard]] PhosphorServicePolkit::AuthRequest* activeRequest() const;
    [[nodiscard]] qint64 requesterPid() const;
    [[nodiscard]] QString requesterName() const;
    [[nodiscard]] QString requesterProgram() const;
    [[nodiscard]] QString requesterResource() const;
    [[nodiscard]] QString lastError() const;
    [[nodiscard]] QString info() const;
    [[nodiscard]] QString phase() const;
    [[nodiscard]] bool inputReady() const;
    [[nodiscard]] bool busy() const;
    [[nodiscard]] bool canRetry() const;
    [[nodiscard]] QString promptScreen() const;
    [[nodiscard]] QRect anchorRect() const;

    /// Answer the active PAM prompt. Clears `lastError`.
    Q_INVOKABLE void respond(const QString& response);
    Q_INVOKABLE void selectIdentity(int index);
    Q_INVOKABLE void retry();
    Q_INVOKABLE void clearError();
    /// Decline the active request.
    Q_INVOKABLE void cancel();

    /// Where shell.qml put the prompt: the screen it opened on and, when
    /// the requester has a window there, that window's rect in the
    /// screen's pixels (an empty rect otherwise). Cleared with the request.
    Q_INVOKABLE void setPlacement(const QString& screenName, const QRect& anchorRect);

    /// Every output's name, for the placement-map walk.
    [[nodiscard]] Q_INVOKABLE QStringList screenNames() const;

    /// The QScreen called `name`, or the primary output for an empty or
    /// unknown name. Marked CppOwnership before it crosses into QML so
    /// the JS GC never deletes a live screen.
    [[nodiscard]] Q_INVOKABLE QScreen* screenNamed(const QString& name) const;

    /// The requesting process's pid from polkit's details: the subject
    /// (the application) first, else the caller (the mechanism). 0 when
    /// neither is present.
    [[nodiscard]] static qint64 pidFromDetails(const QVariantMap& details);

    /// `/proc/<pid>/comm`, or empty.
    [[nodiscard]] static QString processName(qint64 pid);

    struct ProcessInfo
    {
        qint64 pid = 0;
        qint64 ppid = 0;
        QString comm;
        QString exeName;
    };
    using ProcessInfoReader = std::function<ProcessInfo(qint64)>;

    /// Reads `/proc/<pid>/{comm,exe,stat}` for PID ancestry and executable name.
    [[nodiscard]] static ProcessInfo readProcessInfo(qint64 pid);

    /// Resolves the best window and output (`windowId`, `screenName`,
    /// `anchorRect`) for the requesting @p pid across compositor window
    /// snapshots and foreign toplevel descriptors.
    [[nodiscard]] Q_INVOKABLE QVariantMap findWindowByPid(qint64 pid, const QVariantList& compositorWindows,
                                                          const QVariantList& toplevelWindows = {}) const;

    /// Pure PID/ancestry window resolver with injectable process reader.
    [[nodiscard]] static QVariantMap resolveWindowForPid(qint64 pid, const QStringList& extraAppHints,
                                                         const QVariantList& compositorWindows,
                                                         const QVariantList& toplevelWindows,
                                                         const ProcessInfoReader& reader = {});

Q_SIGNALS:
    void registeredChanged();
    void activeRequestChanged();
    void lastErrorChanged();
    void infoChanged();
    void stateChanged();
    void promptRequested(const QString& prompt, bool echo);
    void placementChanged();

private:
    void setLastError(const QString& error);
    void setInfo(const QString& info);
    void onRegistrationFailed();
    void onPolkitdStarted();

    PhosphorServicePolkit::PolkitAgent m_agent;
    std::chrono::milliseconds m_firstRetry;
    std::chrono::milliseconds m_nextRetry;
    QTimer m_retryTimer;
    QDBusServiceWatcher m_polkitd;
    bool m_registering = false;
    // A new polkitd came while a try waited, perhaps for the old one.
    bool m_retryAtOnce = false;
    bool m_failureLogged = false;
    PhosphorLayer::IScreenProvider* m_screens;
    QString m_lastError;
    QString m_info;
    QPointer<PhosphorServicePolkit::AuthRequest> m_currentRequest;
    QString m_promptScreen;
    QRect m_anchorRect;
};

} // namespace PhosphorShellApp
