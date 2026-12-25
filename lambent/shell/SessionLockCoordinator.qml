// SPDX-FileCopyrightText: 2026 Phosphor Works Team
// SPDX-License-Identifier: GPL-3.0-or-later

import QtQml
import Phosphor.Service.Lock
import Phosphor.Service.Session

// Composition root for the lock-before-sleep handshake. phosphor-service-lock
// (authentication + the ext-session-lock-v1 surface) and
// phosphor-service-session (the logind edge: capabilities, actions,
// inhibitors, PrepareForSleep) stay independent libraries; this is the one
// place that instantiates both and wires them together, so the shell owns the
// integration and neither service depends on the other.
//
// The handshake: session holds a logind delay inhibitor on "sleep", so when the
// system is about to sleep logind waits on us. We lock, and once the lock
// surface is up we release the inhibitor and suspend proceeds with the session
// already locked. This closes the race that a plugin shell cannot: an
// externally-initiated suspend (lid, `systemctl suspend`, idle) locks first.
QtObject {
    id: coordinator

    property QtObject session: null
    property QtObject lock: null
    property QtObject compositorLive: typeof CompositorLive !== "undefined" ? CompositorLive : null
    property QtObject idleController: typeof IdleRegistry !== "undefined" ? IdleRegistry : null
    property QtObject inhibitPortal: typeof InhibitRegistry !== "undefined" ? InhibitRegistry : null
    property bool _awaitingSleepLock: false
    // The lock surfaces are on screen: from the lock request to the end of the
    // unlock fade. SessionLockScreens sets it.
    property bool surfacesShown: false
    property bool _relockOnUnlocked: false
    property bool _awaitingLogoutQueryEnd: false

    property Component _defaultLockComponent: Component {
        LockService {}
    }

    property Component _defaultSessionComponent: Component {
        SessionHost {
            // An external polkit prompt cannot appear over ext-session-lock.
            interactive: !(coordinator.lock && coordinator.lock.locked)
        }
    }

    Component.onCompleted: {
        if (coordinator.lock === null)
            coordinator.lock = _defaultLockComponent.createObject(coordinator);
        if (coordinator.session === null)
            coordinator.session = _defaultSessionComponent.createObject(coordinator);
        coordinator._syncScreensaverState();
    }

    onLockChanged: coordinator._syncScreensaverState()
    onSurfacesShownChanged: Qt.callLater(coordinator._relock)

    onInhibitPortalChanged: {
        coordinator._awaitingLogoutQueryEnd = false;
        coordinator._syncScreensaverState();
    }

    function _syncScreensaverState(): void {
        if (coordinator.inhibitPortal)
            coordinator.inhibitPortal.setScreensaverActive(!!(coordinator.lock && coordinator.lock.locked));
    }

    function handleAboutToSleep(): void {
        if (!coordinator.session)
            return;

        // When Phosphor is connected and reports its session policy, avoid
        // racing its sleep delay inhibitor or overriding lockBeforeSleep=false.
        if (coordinator.compositorLive && coordinator.compositorLive.connected && coordinator.compositorLive.sessionStatusKnown) {
            if (!coordinator.compositorLive.sessionLockBeforeSleep || coordinator.compositorLive.compositorOwnsSleepLock) {
                coordinator.session.allowSleep();
                return;
            }
        }

        // Unsupported lock service: release immediately so suspend never stalls.
        if (!coordinator.lock || !coordinator.lock.supported) {
            coordinator.session.allowSleep();
            return;
        }

        const state = coordinator.lock.state;
        // Already locked (idle or authenticating): release immediately.
        if (state === LockService.Locked || state === LockService.Authenticating) {
            coordinator.session.allowSleep();
            return;
        }
        // A lock transition is already in flight (for example, from `lambentctl call lock.lock`):
        // wait for onStateChanged to call allowSleep() without issuing a duplicate lock.
        if (state === LockService.Locking) {
            coordinator._awaitingSleepLock = true;
            return;
        }
        // An unlock is finishing: lock again after it.
        if (coordinator._unlockIsFinishing()) {
            coordinator._relockOnUnlocked = true;
            coordinator._awaitingSleepLock = true;
            return;
        }
        if (state === LockService.Unlocked) {
            coordinator._awaitingSleepLock = true;
            coordinator.lock.lock();
            coordinator._settleSleep();
            return;
        }
        coordinator.session.allowSleep();
    }

    // Locks the session. False when the compositor cannot lock.
    function requestLock(): bool {
        if (!coordinator.lock || !coordinator.lock.supported)
            return false;
        if (coordinator._unlockIsFinishing())
            coordinator._relockOnUnlocked = true;
        else
            coordinator.lock.lock();
        return true;
    }

    // A lock surface belongs to one lock. A new lock needs new surfaces, so the
    // surfaces of the last lock must go before it starts.
    function _unlockIsFinishing(): bool {
        const state = coordinator.lock.state;
        return state === LockService.Releasing || (state === LockService.Unlocked && coordinator.surfacesShown);
    }

    function _relock(): void {
        if (!coordinator._relockOnUnlocked || !coordinator.lock || coordinator._unlockIsFinishing())
            return;
        coordinator._relockOnUnlocked = false;
        coordinator.lock.lock();
        coordinator._settleSleep();
    }

    // Ends a pending sleep handshake when the lock is Locked, Authenticating or
    // refused.
    function _settleSleep(): void {
        if (!coordinator._awaitingSleepLock || coordinator.lock.state === LockService.Locking)
            return;
        coordinator._awaitingSleepLock = false;
        coordinator.session.allowSleep();
    }

    function _performLogout(): void {
        if (coordinator.compositorLive && coordinator.compositorLive.connected && coordinator.compositorLive.requestLogout())
            return;
        if (coordinator.session)
            coordinator.session.terminateSession();
    }

    function handleLogoutRequested(): void {
        if (coordinator._awaitingLogoutQueryEnd) {
            if (coordinator.inhibitPortal && coordinator.inhibitPortal.queryEndActive)
                return;
            coordinator._awaitingLogoutQueryEnd = false;
        }
        if (coordinator.inhibitPortal && (coordinator.inhibitPortal.queryEndActive || coordinator.inhibitPortal.monitorCount > 0)) {
            coordinator._awaitingLogoutQueryEnd = true;
            if (!coordinator.inhibitPortal.beginSessionQueryEnd() && coordinator._awaitingLogoutQueryEnd) {
                coordinator._awaitingLogoutQueryEnd = false;
                coordinator.inhibitPortal.markSessionEnding();
                coordinator._performLogout();
            }
            return;
        }
        if (coordinator.inhibitPortal)
            coordinator.inhibitPortal.markSessionEnding();
        coordinator._performLogout();
    }

    property Connections sessionConnections: Connections {
        target: coordinator.session

        // A lock was requested through logind (a hardware lock key, `loginctl
        // lock-session`, or our own session.lock()): raise the lock surface.
        function onLockRequested(): void {
            coordinator.requestLock();
        }

        // The system is about to sleep and logind is holding on our delay
        // inhibitor: coordinate with the compositor or lock now before suspend.
        function onAboutToSleep(): void {
            coordinator.handleAboutToSleep();
        }

        // On resume from sleep, end a stale sleep handshake, refresh
        // compositor session status, wake idle-blanked displays, and re-arm
        // idle stage tracking for the next inactivity cycle.
        function onPrepareForSleep(beforeSleep: bool): void {
            if (!beforeSleep) {
                coordinator._awaitingSleepLock = false;
                if (coordinator.compositorLive && coordinator.compositorLive.connected)
                    coordinator.compositorLive.refreshSessionStatus();
                if (coordinator.idleController) {
                    if (typeof coordinator.idleController.handleSystemResumed === "function")
                        coordinator.idleController.handleSystemResumed();
                    else if (typeof coordinator.idleController.handleResumed === "function")
                        coordinator.idleController.handleResumed();
                    else if (typeof coordinator.idleController.wakeOutputsFromIdle === "function")
                        coordinator.idleController.wakeOutputsFromIdle();
                }
            }
        }

        // Prefer graceful compositor shutdown (`session.quit` over Phosphor IPC)
        // and fall back to logind `Session.Terminate` on other compositors.
        function onLogoutRequested(): void {
            coordinator.handleLogoutRequested();
        }
    }

    property Connections compositorConnections: Connections {
        target: coordinator.compositorLive

        function onLogoutFailed(): void {
            if (coordinator.session)
                coordinator.session.terminateSession();
        }
    }

    property Connections inhibitConnections: Connections {
        target: coordinator.inhibitPortal

        function onQueryEndCompleted(): void {
            if (!coordinator._awaitingLogoutQueryEnd)
                return;
            coordinator._awaitingLogoutQueryEnd = false;
            if (coordinator.inhibitPortal)
                coordinator.inhibitPortal.markSessionEnding();
            coordinator._performLogout();
        }

        function onQueryEndCanceled(): void {
            coordinator._awaitingLogoutQueryEnd = false;
        }
    }

    property Connections lockConnections: Connections {
        target: coordinator.lock

        // Complete a pending sleep handshake when the lock settles (whether
        // Locked, Authenticating, or refused back to Unlocked) and re-lock if
        // sleep arrived during Releasing.
        function onStateChanged(): void {
            coordinator._syncScreensaverState();
            if (!coordinator.lock || !coordinator.session)
                return;
            if (coordinator._relockOnUnlocked)
                Qt.callLater(coordinator._relock);
            else
                coordinator._settleSleep();
        }
    }
}
