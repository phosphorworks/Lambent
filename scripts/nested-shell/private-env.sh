# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Sourced, never run: the private environment of a nested session, in one place
# for run-nested.sh, which gives it to the session bus and so to every service
# that the bus starts, and for shell.sh, which gives it to the shell that it
# starts. Two copies of the list drift. test_run_nested.py tests it.

# drop_home_dirs LIST: the colon-separated LIST without the entries in the
# user's home (a flatpak export, ~/.config/kdedefaults, a Nix profile),
# compared as written and as canonical paths: ~/.nix-profile is a link out of
# the home, but its entries still name the home. Call it while HOME is still
# the user's.
drop_home_dirs() {
    local home home_real kept="" dir path dirs
    home=$(realpath -s -m -- "${HOME:-/nonexistent}")
    home_real=$(realpath -m -- "${HOME:-/nonexistent}")
    IFS=: read -r -a dirs <<< "$1"
    for dir in "${dirs[@]}"; do
        [ -n "$dir" ] || continue
        for path in "$(realpath -s -m -- "$dir")" "$(realpath -m -- "$dir")"; do
            case "$path/" in
                "$home"/* | "$home_real"/*) continue 2 ;;
            esac
        done
        kept="${kept:+$kept:}$dir"
    done
    printf '%s' "$kept"
}

# use_private_environment HOME_DIR: HOME is HOME_DIR, and no variable names the
# host display, session bus, terminal, editor, agents, shell socket,
# appearance socket (the colors of the host shell) or placement socket (the
# windows of the host). XDG_RUNTIME_DIR and the XDG homes are the caller's to set. PATH stays: the build tree and the
# tools of the session are on it.
use_private_environment() {
    local entry name
    export HOME="$1"
    unset WAYLAND_DISPLAY WAYLAND_SOCKET DISPLAY XAUTHORITY ICEAUTHORITY SESSION_MANAGER NOTIFY_SOCKET \
        DBUS_SESSION_BUS_ADDRESS DBUS_SYSTEM_BUS_ADDRESS DBUS_STARTER_ADDRESS DBUS_STARTER_BUS_TYPE \
        AT_SPI_BUS_ADDRESS SSH_AUTH_SOCK SSH_AGENT_PID GPG_AGENT_INFO GNUPGHOME TMUX TMUX_PANE NVIM \
        PULSE_SERVER PIPEWIRE_REMOTE PIPEWIRE_RUNTIME_DIR SWAYSOCK LAMBENT_SOCKET PHOSPHOR_APPEARANCE_SOCKET \
        PHOSPHOR_PLACEMENT_SOCKET
    # The variables of a terminal pane or an editor: they name its control
    # socket, its session and its agents. The names come from env -0, not
    # compgen, which a bash built without completion (Nix's) does not have.
    while IFS= read -r -d '' entry; do
        name="${entry%%=*}"
        case "$name" in
            AFTERGLOW_* | KITTY_* | KONSOLE_* | WEZTERM_* | ALACRITTY_* | VSCODE_*) unset "$name" ;;
        esac
    done < <(env -0)
}
