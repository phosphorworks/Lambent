#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later
#
# (Re)start the build-tree lambent inside the nested session.
# QML edits in the seeded config hot-reload on their own; this exists for
# the C++ side — rebuild, run shell.sh, and the new binary is live in
# seconds. Evicts a previous harness shell by recorded pid first, so
# there is exactly one shell with a known pid and log per session.
#
#   log:    $LAMBENT_NESTED_DIR/shell.log   (QT_FORCE_STDERR_LOGGING is already
#           in env.sh, so category output lands here, not in journald)
#   socket: $LAMBENT_NESTED_DIR/lambent.sock  (via $LAMBENT_SOCKET, a
#           per-session path, so a shell on the HOST session keeps its own
#           $XDG_RUNTIME_DIR/lambent.sock undisturbed)
#   pid:    $LAMBENT_NESTED_DIR/shell.pid
set -eu

# These scripts live two levels below the repository root, where the build
# tree and lambent/ are. nest-dir.sh resolves the session's state dir the way
# run-nested.sh does (LAMBENT_NESTED_SESSION included).
SCRIPTS="$(cd "$(dirname "$0")" && pwd)"
REPO="$(cd "$SCRIPTS/../.." && pwd)"
. "$SCRIPTS/nest-dir.sh"

if [ ! -f "$NEST/env.sh" ]; then
    echo "no nested session in $NEST (run scripts/nested-shell/run-shell.sh first)" >&2
    exit 1
fi
# shellcheck disable=SC1091
. "$NEST/env.sh"
BUILD="${LAMBENT_BUILD:-build}"
case "$BUILD" in
    /*) ;;
    *) BUILD="$REPO/$BUILD" ;;
esac

# Evict by RECORDED pid, never by name: a pkill pattern would also hit a
# shell running against the host session in another terminal.
if [ -f "$NEST/shell.pid" ]; then
    OLD=$(cat "$NEST/shell.pid")
    case "$OLD" in
        *[!0-9]*|'') ;;
        *)
            if kill -0 "$OLD" 2>/dev/null; then
                kill "$OLD" 2>/dev/null || true
                # Bounded wait so a wedged shell cannot hang the restart.
                for _ in $(seq 1 30); do
                    kill -0 "$OLD" 2>/dev/null || break
                    sleep 0.1
                done
                kill -9 "$OLD" 2>/dev/null || true
            fi
            ;;
    esac
    rm -f "$NEST/shell.pid"
fi

export LAMBENT_SOCKET="$NEST/lambent.sock"
# The seeded shell.qml is an editable COPY; this script restarts the binary
# and deliberately does NOT re-seed, so live edits under the nested config
# survive a restart. That is the intended workflow and it has one sharp
# edge: edit the REPO's shell.qml, restart here, and the session keeps
# running the older seeded copy with no sign that it did. It reads as the
# edit having no effect, which is a very expensive way to be wrong — it
# cost an afternoon's misdiagnosis once, chasing a fix that was never
# actually loaded.
#
# So say so. Non-destructive on purpose: re-seeding automatically would
# throw away exactly the live edits the seed exists to allow.
SEEDED_SHELL="$NEST/home/config/phosphor-works/lambent/shell.qml"
REPO_SHELL="$REPO/lambent/shell/shell.qml"
if [ -f "$SEEDED_SHELL" ] && [ "$REPO_SHELL" -nt "$SEEDED_SHELL" ]; then
    echo "note: $REPO_SHELL is newer than the seeded copy; this restart will run the OLD one." >&2
    echo "      cp '$REPO_SHELL' '$SEEDED_SHELL'   (or re-run run-shell.sh to reseed everything)" >&2
fi

# The shell and every program that it starts get the private environment of
# the session (private-env.sh), as the services of the nested bus do. The
# session's bus, display, PipeWire and IPC socket come from env.sh and above,
# so they are set again.
(
    . "$SCRIPTS/private-env.sh"
    SESSION_BUS="$DBUS_SESSION_BUS_ADDRESS"
    SESSION_DISPLAY="$WAYLAND_DISPLAY"
    SESSION_PIPEWIRE="$PIPEWIRE_RUNTIME_DIR"
    use_private_environment "$NEST/home"
    export DBUS_SESSION_BUS_ADDRESS="$SESSION_BUS" WAYLAND_DISPLAY="$SESSION_DISPLAY" \
        PIPEWIRE_RUNTIME_DIR="$SESSION_PIPEWIRE" LAMBENT_SOCKET="$NEST/lambent.sock"
    exec nohup "$BUILD/bin/lambent" > "$NEST/shell.log" 2>&1
) &
echo $! > "$NEST/shell.pid"

# Up means the IPC socket is bound: the shell binds it early in main, so
# it doubles as the liveness probe, and it is the thing every ctl.sh
# caller is about to need anyway.
for _ in $(seq 1 50); do
    [ -S "$LAMBENT_SOCKET" ] && break
    if ! kill -0 "$(cat "$NEST/shell.pid")" 2>/dev/null; then
        echo "lambent exited at startup; its log:" >&2
        cat "$NEST/shell.log" >&2
        exit 1
    fi
    sleep 0.1
done
if [ ! -S "$LAMBENT_SOCKET" ]; then
    echo "shell is running but never bound $LAMBENT_SOCKET; see $NEST/shell.log" >&2
    exit 1
fi
echo "lambent up (pid $(cat "$NEST/shell.pid"), log $NEST/shell.log, socket $LAMBENT_SOCKET)"
