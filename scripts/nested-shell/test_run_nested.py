#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Phosphor Works Team
# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests the environment that run-nested.sh gives its nested session bus, and with it every service that the bus
starts, and the environment that shell.sh gives the shell. It runs run-nested.sh with a stand-in build tree and a
stand-in compositor (LAMBENT_NESTED_COMPOSITOR). The stand-in compositor makes the bus start a stub service before it
binds its socket, and another one after env.sh is written. Each stub writes its environment. The caller's environment is
that of a user in a terminal pane: a home, a runtime directory, a display, a session bus and an Afterglow socket, all
in a temporary directory. No real compositor, service or file of the user is reached. Skips (exit code 77) without
dbus-run-session, dbus-update-activation-environment, gdbus, flock or realpath, or where dbus-run-session cannot start a
bus."""
import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import tempfile
import unittest

HERE = Path(__file__).resolve().parent

# The stand-in compositor. It writes its own environment and starts the early stub, while run-nested.sh still waits
# for its socket and has not updated the activation environment of the bus. Then it binds a socket, and when env.sh is
# there it starts the late stub, which gets the activation environment of the session.
COMPOSITOR = """import os, socket, subprocess, time
from pathlib import Path
out = Path(os.environ["LAMBENT_TEST_OUT"])
(out / "compositor.env").write_bytes(b"\\0".join(f"{k}={v}".encode() for k, v in os.environ.items()))

def wait_for(path, tries):
    for _ in range(tries):
        if path.exists():
            return
        time.sleep(0.1)

def start(name, result):
    # The stub takes no name, so the call fails only when the bus gives up on it: do not wait for its answer.
    call = subprocess.Popen(["gdbus", "call", "--session", "--timeout", "5", "--dest", name, "--object-path", "/",
                             "--method", "org.freedesktop.DBus.Peer.Ping"],
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    wait_for(out / result, 50)
    call.kill()
    call.wait()

start("org.phosphor_works.EarlyProbe", "early.env")
listener = socket.socket(socket.AF_UNIX)
listener.bind(os.path.join(os.environ["XDG_RUNTIME_DIR"], "wayland-test"))
wait_for(Path(os.environ["NEST"]) / "env.sh", 100)
start("org.phosphor_works.EnvProbe", "stub.env")
"""

# The stand-in shell for shell.sh: writes its environment, binds the IPC socket that shell.sh waits for, and exits.
SHELL = """#!/usr/bin/env python3
import os, socket, time
from pathlib import Path
out = Path(os.environ["LAMBENT_TEST_OUT"])
(out / "shell.env").write_bytes(b"\\0".join(f"{k}={v}".encode() for k, v in os.environ.items()))
listener = socket.socket(socket.AF_UNIX)
listener.bind(os.environ["LAMBENT_SOCKET"])
time.sleep(1)
"""

# The stub service: writes its environment, and exits without a name of its own.
STUB = """#!/bin/sh
env -0 > "$1.tmp" && mv "$1.tmp" "$1"
"""


def read_env(path):
    return dict(entry.split("=", 1) for entry in path.read_text().split("\0") if "=" in entry)


TOOLS = ("dbus-run-session", "dbus-update-activation-environment", "gdbus", "flock", "realpath", "bash")


def session_bus_starts():
    """Whether dbus-run-session can start a bus here. A build sandbox (Nix) has the tools but no session.conf."""
    if not all(shutil.which(tool) for tool in TOOLS):
        return False
    try:
        return subprocess.run(["dbus-run-session", "--", "true"], stdin=subprocess.DEVNULL, capture_output=True,
                              timeout=30).returncode == 0
    except subprocess.TimeoutExpired:
        return False


@unittest.skipUnless(session_bus_starts(), "needs a session bus from dbus-run-session, and " + ", ".join(TOOLS))
class NestedBusEnvironment(unittest.TestCase):
    def setUp(self):
        # Under /tmp, so that the paths of the sockets stay short.
        self.directory = tempfile.TemporaryDirectory(prefix="lambent-nested-test-", dir="/tmp")
        self.addCleanup(self.directory.cleanup)
        tmp = Path(self.directory.name)
        self.out = tmp / "out"
        self.out.mkdir()

        # The build tree, with the binary that run-nested.sh checks for.
        build = tmp / "build"
        (build / "bin").mkdir(parents=True)
        (build / "bin/lambent").write_text(SHELL.replace("/usr/bin/env python3", sys.executable, 1))
        (build / "bin/lambent").chmod(0o755)

        # The stand-in compositor, and a system data directory with the stub service.
        compositor = tmp / "compositor.py"
        compositor.write_text(COMPOSITOR)
        stub = tmp / "stub.sh"
        stub.write_text(STUB)
        stub.chmod(0o755)
        system = tmp / "system"
        (system / "dbus-1/services").mkdir(parents=True)
        for name, result in (("EnvProbe", "stub.env"), ("EarlyProbe", "early.env")):
            (system / f"dbus-1/services/org.phosphor_works.{name}.service").write_text(
                f"[D-BUS Service]\nName=org.phosphor_works.{name}\nExec={stub} {self.out / result}\n")

        # The user: a home with a data directory in XDG_DATA_DIRS, a runtime directory, and a terminal pane of a
        # desktop session.
        self.home = tmp / "home"
        (self.home / ".local/share/flatpak/exports/share").mkdir(parents=True)
        # A Nix profile: a link out of the home, whose entries still name the home.
        (tmp / "nix-profile/share").mkdir(parents=True)
        (self.home / ".nix-profile").symlink_to(tmp / "nix-profile")
        self.runtime = tmp / "user-run"
        self.runtime.mkdir(mode=0o700)
        self.nest = self.runtime / "lambent-nested"
        self.env = {
            "PATH": os.environ.get("PATH", "/usr/bin:/bin"),
            "LANG": os.environ.get("LANG", "C.UTF-8"),
            "HOME": str(self.home),
            "XDG_RUNTIME_DIR": str(self.runtime),
            "XDG_CONFIG_HOME": str(self.home / ".config"),
            "XDG_DATA_HOME": str(self.home / ".local/share"),
            "XDG_DATA_DIRS": f"{self.home}/.local/share/flatpak/exports/share:{self.home}/.nix-profile/share:{system}:"
                             "/usr/share",
            "XDG_CONFIG_DIRS": f"{self.home}/.config/kdedefaults:/etc/xdg",
            "AT_SPI_BUS_ADDRESS": f"unix:path={self.runtime}/at-spi/bus",
            "KITTY_LISTEN_ON": f"unix:{self.runtime}/kitty",
            "WAYLAND_DISPLAY": "wayland-user",
            "DISPLAY": ":42",
            "XAUTHORITY": str(self.home / ".Xauthority"),
            "DBUS_SESSION_BUS_ADDRESS": f"unix:path={self.runtime}/bus",
            "DBUS_SYSTEM_BUS_ADDRESS": f"unix:path={self.runtime}/system_bus_socket",
            "AFTERGLOW_SOCKET": str(self.runtime / "afterglow-wayland-user.sock"),
            "AFTERGLOW_PANE_ID": "7",
            "AFTERGLOW_SESSION": "work",
            "SSH_AUTH_SOCK": str(self.runtime / "ssh-agent.socket"),
            "LAMBENT_BUILD": str(build),
            "LAMBENT_NESTED_COMPOSITOR": f"{sys.executable} -I {compositor}",
            "LAMBENT_TEST_OUT": str(self.out),
        }

    def run_session(self, env=None):
        for result in ("stub.env", "early.env"):
            (self.out / result).unlink(missing_ok=True)
        with (self.out / "session.log").open("w") as log:
            # A group of its own, so that a run that hangs ends with its bus and its compositor.
            process = subprocess.Popen(["bash", HERE / "run-nested.sh", "1"], env=env or self.env,
                                       stdin=subprocess.DEVNULL, stdout=log, stderr=subprocess.STDOUT,
                                       start_new_session=True)
            try:
                # Below the CTest timeout of 120 s, so that a session that hangs ends here, with its group.
                status = process.wait(timeout=25)
            except subprocess.TimeoutExpired:
                os.killpg(process.pid, signal.SIGKILL)
                process.wait()
                status = None
        log = (self.out / "session.log").read_text()
        self.assertEqual(status, 0, log)
        for result in ("stub.env", "early.env"):
            self.assertTrue((self.out / result).exists(), f"the nested bus started no service ({result}):\n" + log)
        early = read_env(self.out / "early.env")
        # A service that starts before the activation environment changes gets the private environment and no
        # display at all.
        self.assert_private(early, "early service")
        for name in ("WAYLAND_DISPLAY", "DISPLAY"):
            self.assertFalse(early.get(name), (name, early.get(name)))
        return read_env(self.out / "stub.env"), read_env(self.out / "compositor.env")

    def assert_private(self, env, what):
        nest = str(self.nest)
        with self.subTest(what=what):
            self.assertEqual(env.get("HOME"), f"{nest}/home")
            self.assertEqual(env.get("XDG_RUNTIME_DIR"), f"{nest}/runtime")
            for name in ("XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_CACHE_HOME", "XDG_STATE_HOME"):
                self.assertTrue(env.get(name, "").startswith(f"{nest}/home/"), (name, env.get(name)))
            for name in ("XDG_DATA_DIRS", "XDG_CONFIG_DIRS"):
                self.assertNotIn(str(self.home), env.get(name, ""), name)
            for name in ("DISPLAY", "XAUTHORITY", "DBUS_SYSTEM_BUS_ADDRESS", "AFTERGLOW_SOCKET", "AFTERGLOW_PANE_ID",
                         "AFTERGLOW_SESSION", "SSH_AUTH_SOCK", "AT_SPI_BUS_ADDRESS", "KITTY_LISTEN_ON"):
                self.assertFalse(env.get(name), (name, env.get(name)))
            self.assertNotEqual(env.get("DBUS_SESSION_BUS_ADDRESS"), self.env["DBUS_SESSION_BUS_ADDRESS"])
            # PipeWire stays the host's, as env.sh gives it to the shell.
            self.assertEqual(env.get("PIPEWIRE_RUNTIME_DIR"), str(self.runtime))
            for name, value in env.items():
                self.assertFalse(value == str(self.home) or value.startswith(f"{self.home}/"), (name, value))

    def test_a_service_of_the_nested_bus_gets_the_private_environment(self):
        stub, compositor = self.run_session()
        self.assert_private(stub, "service")
        # The nested compositor, not the host one.
        self.assertEqual(stub.get("WAYLAND_DISPLAY"), "wayland-test")
        self.assertTrue(stub.get("DBUS_STARTER_ADDRESS"))
        self.assert_private(compositor, "compositor")
        # The headless backend has no host display.
        self.assertFalse(compositor.get("WAYLAND_DISPLAY"), compositor.get("WAYLAND_DISPLAY"))

    def test_the_visible_backend_reaches_the_host_display_in_the_compositor_only(self):
        self.env["LAMBENT_NESTED_VISIBLE"] = "1"
        stub, compositor = self.run_session()
        self.assert_private(stub, "service")
        self.assertEqual(stub.get("WAYLAND_DISPLAY"), "wayland-test")
        self.assertEqual(compositor.get("WAYLAND_DISPLAY"), f"{self.runtime}/wayland-user")
        self.assertEqual(compositor.get("HOME"), f"{self.nest}/home")

    def test_env_sh_names_the_private_session(self):
        self.run_session()
        env_sh = (self.nest / "env.sh").read_text()
        self.assertIn(f"export XDG_RUNTIME_DIR='{self.nest}/runtime'", env_sh)
        self.assertIn(f"export LAMBENT_NESTED_HOST_RUNTIME_DIR='{self.runtime}'", env_sh)
        self.assertIn("export WAYLAND_DISPLAY='wayland-test'", env_sh)
        self.assertNotIn(str(self.home), env_sh)

    def test_a_shell_that_sourced_env_sh_starts_the_session_again(self):
        self.run_session()
        # A shell of the host with its appearance and placement sockets: the nested session follows its own shell.
        host = dict(self.env, PHOSPHOR_APPEARANCE_SOCKET=str(self.runtime / "phosphor-appearance.sock"),
                    PHOSPHOR_PLACEMENT_SOCKET=str(self.runtime / "phosphor-placement-wayland-0.sock"))
        sourced = subprocess.run(["bash", "-c", '. "$1/env.sh" && env -0', "bash", str(self.nest)], env=host,
                                 capture_output=True, text=True, check=True, timeout=30).stdout
        env = dict(entry.split("=", 1) for entry in sourced.split("\0") if "=" in entry)
        self.assertEqual(env["XDG_RUNTIME_DIR"], f"{self.nest}/runtime")
        self.assertNotIn("PHOSPHOR_APPEARANCE_SOCKET", env)
        self.assertNotIn("PHOSPHOR_PLACEMENT_SOCKET", env)
        stub, _ = self.run_session(env)
        self.assert_private(stub, "service")
        self.assertEqual(stub.get("WAYLAND_DISPLAY"), "wayland-test")


    def test_shell_sh_starts_the_shell_in_the_private_environment(self):
        self.run_session()
        result = subprocess.run(["bash", HERE / "shell.sh"], env=self.env, stdin=subprocess.DEVNULL,
                                capture_output=True, text=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        shell = read_env(self.out / "shell.env")
        self.assert_private(shell, "shell")
        self.assertEqual(shell.get("WAYLAND_DISPLAY"), "wayland-test")
        self.assertEqual(shell.get("LAMBENT_SOCKET"), f"{self.nest}/lambent.sock")
        env_sh = (self.nest / "env.sh").read_text()
        self.assertIn(f"export DBUS_SESSION_BUS_ADDRESS='{shell.get('DBUS_SESSION_BUS_ADDRESS')}'", env_sh)


class PrivateEnvironmentHelper(unittest.TestCase):
    """The functions of private-env.sh."""

    def test_the_helper_keeps_no_session_variable(self):
        env = {"PATH": os.environ.get("PATH", "/usr/bin:/bin"), "HOME": "/home/user", "WAYLAND_DISPLAY": "wayland-0",
               "DISPLAY": ":0", "DBUS_SESSION_BUS_ADDRESS": "unix:path=/run/user/1000/bus",
               "AFTERGLOW_SOCKET": "/run/user/1000/a.sock", "KITTY_PID": "1", "KONSOLE_DBUS_SESSION": "/S",
               "VSCODE_IPC_HOOK_CLI": "/run/v", "SSH_AUTH_SOCK": "/run/ssh", "LAMBENT_SOCKET": "/run/l.sock",
               "PHOSPHOR_APPEARANCE_SOCKET": "/run/user/1000/phosphor-appearance.sock",
               "PHOSPHOR_PLACEMENT_SOCKET": "/run/user/1000/phosphor-placement-wayland-0.sock", "LANG": "C.UTF-8"}
        out = subprocess.run(["bash", "-c", '. "$1" && use_private_environment /nest/home && env -0', "bash",
                              str(HERE / "private-env.sh")], env=env, capture_output=True, text=True,
                             check=True, timeout=30).stdout
        result = dict(entry.split("=", 1) for entry in out.split("\0") if "=" in entry)
        self.assertEqual(result["HOME"], "/nest/home")
        self.assertEqual((result["PATH"], result["LANG"]), (env["PATH"], "C.UTF-8"))
        for name in ("WAYLAND_DISPLAY", "DISPLAY", "DBUS_SESSION_BUS_ADDRESS", "AFTERGLOW_SOCKET", "KITTY_PID",
                     "KONSOLE_DBUS_SESSION", "VSCODE_IPC_HOOK_CLI", "SSH_AUTH_SOCK", "LAMBENT_SOCKET",
                     "PHOSPHOR_APPEARANCE_SOCKET", "PHOSPHOR_PLACEMENT_SOCKET"):
            self.assertNotIn(name, result)

    def test_search_paths_in_the_home_go(self):
        out = subprocess.run(["bash", "-c", '. "$1" && drop_home_dirs "$2"', "bash", str(HERE / "private-env.sh"),
                              "/home/user/.config/kdedefaults:/etc/xdg:/home/user/:/home/user2/x"],
                             env={"PATH": os.environ.get("PATH", "/usr/bin:/bin"), "HOME": "/home/user/"},
                             capture_output=True, text=True, check=True, timeout=30).stdout
        self.assertEqual(out, "/etc/xdg:/home/user2/x")

    def test_a_link_out_of_the_home_goes(self):
        with tempfile.TemporaryDirectory() as tmp:
            home = Path(tmp) / "home"
            home.mkdir()
            (Path(tmp) / "profile/share").mkdir(parents=True)
            (home / ".nix-profile").symlink_to(Path(tmp) / "profile")
            out = subprocess.run(["bash", "-c", '. "$1" && drop_home_dirs "$2"', "bash", str(HERE / "private-env.sh"),
                                  f"{home}/.nix-profile/share:/usr/share"],
                                 env={"PATH": os.environ.get("PATH", "/usr/bin:/bin"), "HOME": str(home)},
                                 capture_output=True, text=True, check=True, timeout=30).stdout
        self.assertEqual(out, "/usr/share")


if __name__ == "__main__":
    result = unittest.main(exit=False).result
    if not result.wasSuccessful():
        sys.exit(1)
    # CTest reports a run that checked no session as skipped (SKIP_RETURN_CODE), not as passed.
    sys.exit(77 if result.skipped else 0)
