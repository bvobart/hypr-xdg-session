#!/usr/bin/env python3
"""End-to-end tests: real Firefox in nested, isolated Hyprland instances. See README.md."""

import json
import os
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PLUGIN = ROOT / "hypr-xdg-session.so"
CLIENT = ROOT / "build" / "client"
FIREFOX = os.environ.get("FIREFOX", "/usr/lib/firefox/firefox")
GDK_DIR = os.environ.get("GDK_DIR", "")

HYPRLAND_CONFIG = """
hl.monitor({ output = "", mode = "1280x720@60", position = "auto-right", scale = "1" })
hl.config({ animations = { enabled = false }, xwayland = { enabled = false } })
hl.workspace_rule({ workspace = "3", default_name = "Same name" })
hl.workspace_rule({ workspace = "4", default_name = "Same name" })
"""

FIREFOX_PREFS = {
    "browser.startup.page": 3,
    "browser.startup.homepage": "about:blank",
    "browser.startup.homepage_override.mstone": "ignore",
    "browser.sessionstore.interval": 500,
    "browser.shell.checkDefaultBrowser": False,
    "browser.aboutwelcome.enabled": False,
    "browser.warnOnQuit": False,
    "remote.prefs.recommended": False,  # keep Marionette, used to quit, from changing other preferences
    "app.normandy.enabled": False,
    "datareporting.policy.dataSubmissionEnabled": False,
    "network.captive-portal-service.enabled": False,
    "network.connectivity-service.enabled": False,
    "termsofuse.bypassNotification": True,
}

# Window title -> workspace it is moved to.
LAYOUT = {"Alpha": "3", "Beta": "4", "Gamma": "name:mail and notes", "Delta": "special:web", "Epsilon": "3"}


def wait_for(what, condition, timeout=30):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        if result := condition():
            return result
        time.sleep(0.05)
    raise AssertionError(f"timed out waiting for {what}")


def read_mozlz4(path):
    """Firefox's session files: a 12 byte header and one LZ4 block."""
    data = path.read_bytes()[12:]
    out = bytearray()
    i = 0

    def length(nibble):
        nonlocal i
        total = extra = nibble
        if nibble == 15:
            extra = 255
        while extra == 255:
            extra = data[i]
            total += extra
            i += 1
        return total

    while i < len(data):
        token = data[i]
        i += 1
        literals = length(token >> 4)
        out += data[i : i + literals]
        i += literals
        if i >= len(data):
            break
        offset = data[i] | data[i + 1] << 8
        i += 2
        for _ in range(length(token & 15) + 4):
            out.append(out[-offset])
    return json.loads(out)


class Marionette:
    """Just enough of Firefox's remote control to quit it the way its menu does."""

    def __init__(self, port):
        self.socket = wait_for("Marionette", lambda: self.connect(port))
        self.stream = self.socket.makefile("rb")
        self.receive()
        self.call("WebDriver:NewSession", {})

    @staticmethod
    def connect(port):
        try:
            return socket.create_connection(("127.0.0.1", port), timeout=30)
        except ConnectionRefusedError:
            return None

    def receive(self):
        size = b""
        while (byte := self.stream.read(1)) != b":":
            size += byte
        return json.loads(self.stream.read(int(size)))

    def call(self, command, parameters):
        message = json.dumps([0, 1, command, parameters])
        self.socket.sendall(f"{len(message)}:{message}".encode())
        _, _, error, result = self.receive()
        assert not error, error
        return result


class Rig:
    """One nested Hyprland with its own home, runtime directory, D-Bus and Firefox profile."""

    def __init__(self):
        # Unix socket paths are limited to 107 characters, so keep this short.
        self.dir = Path(tempfile.mkdtemp(prefix="hxs-", dir="/tmp"))
        self.starts = 0
        self.profile = self.dir / "profile"
        self.plugin = self.dir / "plugin.so"
        self.state = self.dir / "state/hypr-xdg-session/sessions.tsv"
        self.processes = []
        self.compositor = self.firefox = self.bus = None
        with socket.create_server(("127.0.0.1", 0)) as free:
            self.port = free.getsockname()[1]
        self.profile.mkdir()
        self.install_plugin()
        (self.dir / "hyprland.lua").write_text(HYPRLAND_CONFIG)
        (self.profile / "user.js").write_text(
            "".join(f"user_pref({json.dumps(k)}, {json.dumps(v)});\n" for k, v in {**FIREFOX_PREFS, "marionette.port": self.port}.items())
        )

    @property
    def runtime(self):
        return self.dir / f"run{self.starts}"

    def env(self, **extra):
        return {
            "HOME": str(self.dir),
            "PATH": "/usr/bin",
            "LANG": "C.UTF-8",
            "XDG_RUNTIME_DIR": str(self.runtime),
            "XDG_STATE_HOME": str(self.dir / "state"),
            "XDG_CURRENT_DESKTOP": "Hyprland",
            "XDG_SESSION_TYPE": "wayland",
            "DBUS_SESSION_BUS_ADDRESS": f"unix:path={self.runtime}/bus",
            **extra,
        }

    def spawn(self, *command, log, **env):
        with open(self.dir / log, "ab") as out:
            process = subprocess.Popen(
                command, env=self.env(**env), stdin=subprocess.DEVNULL, stdout=out, stderr=out, start_new_session=True
            )
        self.processes.append(process)
        return process

    def start_hyprland(self, plugin=True):
        # A new directory each time: services of the previous session may still hold on to the old one.
        self.starts += 1
        self.runtime.mkdir(mode=0o700)
        parent = Path(os.environ["XDG_RUNTIME_DIR"]) / os.environ["WAYLAND_DISPLAY"]
        self.compositor = self.spawn(
            "Hyprland", "--config", str(self.dir / "hyprland.lua"), log="hyprland.log",
            WAYLAND_DISPLAY=str(parent),
            LIBSEAT_BACKEND="none",  # never touch the real seat
            HYPRLAND_NO_SD_VARS="1",
        )
        wait_for("Hyprland", lambda: list(self.runtime.glob("hypr/*/.socket.sock")) and self.hyprctl("-j", "monitors").startswith("["))
        self.hyprctl("output", "create", "headless")
        wait_for("second monitor", lambda: len(json.loads(self.hyprctl("-j", "monitors"))) == 2)
        if plugin:
            self.load_plugin()
        self.bus = self.spawn("dbus-daemon", "--session", "--nofork", f"--address=unix:path={self.runtime}/bus", log="dbus.log")
        wait_for("D-Bus", lambda: (self.runtime / "bus").exists())

    def install_plugin(self):
        """The way hyprpm does it: a new file under the same name, also while the old one is loaded."""
        self.plugin.unlink(missing_ok=True)
        shutil.copy(PLUGIN, self.plugin)

    def load_plugin(self):
        assert self.hyprctl("plugin", "load", str(self.plugin)).strip() == "ok", "plugin did not load"

    def hyprctl(self, *args):
        signature = next(self.runtime.glob("hypr/*")).name
        return subprocess.run(
            ["hyprctl", *args], env=self.env(HYPRLAND_INSTANCE_SIGNATURE=signature), capture_output=True, text=True, timeout=10
        ).stdout

    def dispatch(self, call):
        assert self.hyprctl("dispatch", call).strip() == "ok", call

    def display(self):
        signature = next(self.runtime.glob("hypr/*")).name
        instance = next(i for i in json.loads(self.hyprctl("-j", "instances")) if i["instance"] == signature)
        return instance["wl_socket"]

    def firefox_env(self, stock_gtk):
        gdk = {} if stock_gtk or not GDK_DIR else {"LD_LIBRARY_PATH": GDK_DIR}
        return {"WAYLAND_DISPLAY": self.display(), "MOZ_ENABLE_WAYLAND": "1", **gdk}

    def start_firefox(self, *args, stock_gtk=False):
        self.firefox = self.spawn(FIREFOX, "--marionette", "--profile", str(self.profile), *args, log="firefox.log", **self.firefox_env(stock_gtk))

    def open_window(self, title, stock_gtk=False):
        page = self.dir / f"{title}.html"
        page.write_text(f"<title>{title}</title>{title}")
        if self.firefox is None or self.firefox.poll() is not None:
            self.start_firefox(page.as_uri(), stock_gtk=stock_gtk)
        else:
            subprocess.run(
                [FIREFOX, "--profile", str(self.profile), "--new-window", page.as_uri()],
                env=self.env(**self.firefox_env(stock_gtk)), capture_output=True, timeout=30, check=True,
            )
        return wait_for(f"window {title}", lambda: self.windows().get(title))

    def windows(self):
        """Title -> (workspace as a rule value, monitor name, address)."""
        monitors = {m["id"]: m["name"] for m in json.loads(self.hyprctl("-j", "monitors"))}
        result = {}
        for c in json.loads(self.hyprctl("-j", "clients")):
            title, separator, _ = c["title"].partition(" — ")
            workspace = c["workspace"]
            address = str(workspace["id"]) if workspace.get("id") else workspace["name"]
            if not workspace.get("id") and not address.startswith("special:"):
                address = f"name:{address}"
            if separator:
                result[title] = (address, monitors.get(c["monitor"]), c["address"])
        return result

    def places(self, titles):
        """Title -> workspace, once exactly these windows are open and have loaded their page."""
        windows = wait_for(f"windows {', '.join(titles)}", lambda: (w := self.windows()).keys() == set(titles) and w)
        return {title: window[0] for title, window in windows.items()}

    def lay_out(self, layout, stock_gtk=False):
        for title in layout:
            self.open_window(title, stock_gtk)
        self.move(layout)
        assert self.places(layout) == layout

    def move(self, layout):
        windows = self.windows()
        for title, workspace in layout.items():
            self.dispatch(f'hl.dsp.window.move({{ workspace = "{workspace}", window = "address:{windows[title][2]}", follow = false }})')

    def stored(self):
        lines = self.state.read_text().splitlines() if self.state.exists() else []
        return {f[3]: f[4] for line in lines if (f := line.split("\t"))[0] == "toplevel"}

    def wait_saved(self, layout):
        """Until a crash can no longer lose anything: every window is in Firefox's file and in the plugin's."""
        recovery = self.profile / "sessionstore-backups/recovery.jsonlz4"

        def saved():
            windows = read_mozlz4(recovery)["windows"] if recovery.exists() else []
            places = self.stored()
            return sorted(places.get(w.get("workspaceID"), "") for w in windows) == sorted(layout.values())

        wait_for("Firefox and the plugin to save", saved)

    def quit_firefox(self):
        Marionette(self.port).call("Marionette:Quit", {"flags": ["eAttemptQuit"]})
        self.firefox_gone()
        assert self.firefox.returncode == 0, f"Firefox exited with {self.firefox.returncode}"

    def crash_firefox(self):
        self.firefox.kill()
        self.firefox_gone()

    def firefox_gone(self):
        # Now and then the graphics driver keeps a finished Firefox around for up to a minute.
        self.firefox.wait(120)

    def exit_hyprland(self):
        self.dispatch("hl.dsp.exit()")
        assert self.compositor.wait(30) == 0, f"Hyprland exited with {self.compositor.returncode}"

    def active_workspace(self):
        return str(json.loads(self.hyprctl("-j", "activeworkspace"))["id"])

    def visible(self):
        """What every monitor shows."""
        return {m["name"]: (m["activeWorkspace"]["id"], m["specialWorkspace"]["name"]) for m in json.loads(self.hyprctl("-j", "monitors"))}

    def assert_alive(self):
        assert self.compositor.poll() is None, "Hyprland died"

    def close(self, keep):
        for process in self.processes:
            try:
                os.killpg(process.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            process.wait()
        # D-Bus activates services in their own process groups.
        for environ in Path("/proc").glob("[0-9]*/environ"):
            try:
                if f"HOME={self.dir}".encode() in environ.read_bytes().split(b"\0"):
                    os.kill(int(environ.parent.name), signal.SIGKILL)
            except (OSError, ProcessLookupError):
                pass
        if not keep:
            shutil.rmtree(self.dir, ignore_errors=True)


def restart_and_check(rig, layout):
    visible = rig.visible()
    rig.start_firefox()
    assert (now := rig.places(layout)) == layout, f"got {now}"
    assert rig.visible() == visible, "a monitor shows another workspace"


def test_quit(rig):
    rig.start_hyprland()
    rig.lay_out(LAYOUT)
    rig.wait_saved(LAYOUT)
    rig.quit_firefox()
    restart_and_check(rig, LAYOUT)


def test_quit_right_after_moving(rig):
    rig.start_hyprland()
    rig.lay_out(LAYOUT)
    rig.quit_firefox()
    restart_and_check(rig, LAYOUT)


def test_crash(rig):
    rig.start_hyprland()
    rig.lay_out(LAYOUT)
    rig.wait_saved(LAYOUT)
    rig.crash_firefox()
    restart_and_check(rig, LAYOUT)


def test_logout_with_firefox_open(rig):
    rig.start_hyprland()
    rig.lay_out(LAYOUT)
    rig.wait_saved(LAYOUT)
    rig.exit_hyprland()
    rig.firefox_gone()
    rig.start_hyprland()
    restart_and_check(rig, LAYOUT)


def test_many_windows(rig):
    layout = {f"Window{i:02}": ["3", "4", "5", "name:mail and notes", "special:web"][i % 5] for i in range(15)}
    rig.start_hyprland()
    rig.lay_out(layout)
    rig.wait_saved(layout)
    rig.quit_firefox()
    restart_and_check(rig, layout)


def test_second_monitor(rig):
    """A workspace that is gone comes back on the monitor it was on, not on the focused one."""
    rig.start_hyprland()
    first, second = (m["name"] for m in sorted(json.loads(rig.hyprctl("-j", "monitors")), key=lambda m: m["id"]))
    rig.dispatch(f'hl.dsp.focus({{ monitor = "{second}" }})')
    rig.dispatch('hl.dsp.focus({ workspace = "7" })')
    rig.open_window("Alpha")
    assert rig.windows()["Alpha"][:2] == ("7", second)
    rig.dispatch('hl.dsp.focus({ workspace = "9" })')
    rig.dispatch(f'hl.dsp.focus({{ monitor = "{first}" }})')
    rig.quit_firefox()
    wait_for("workspace 7 to go", lambda: "7" not in {w["name"] for w in json.loads(rig.hyprctl("-j", "workspaces"))})
    restart_and_check(rig, {"Alpha": "7"})
    assert rig.windows()["Alpha"][1] == second


def test_run_without_plugin_in_between(rig):
    """Firefox then forgets the names of its windows. Nothing else may break, and it must work again after."""
    rig.start_hyprland()
    rig.lay_out(LAYOUT)
    rig.wait_saved(LAYOUT)
    rig.exit_hyprland()
    rig.firefox_gone()
    rig.start_hyprland(plugin=False)
    rig.start_firefox()
    rig.places(LAYOUT)
    rig.quit_firefox()
    rig.exit_hyprland()
    rig.start_hyprland()
    rig.start_firefox()
    rig.places(LAYOUT)
    rig.move(LAYOUT)
    rig.quit_firefox()
    restart_and_check(rig, LAYOUT)


def test_recovery_after_run_without_plugin(rig):
    """The steps from the README: Firefox's copy of the session before still has the names."""
    rig.start_hyprland()
    rig.lay_out(LAYOUT)
    rig.quit_firefox()
    rig.exit_hyprland()
    rig.start_hyprland(plugin=False)
    rig.start_firefox()
    assert set(rig.places(LAYOUT).values()) == {rig.active_workspace()}
    rig.load_plugin()
    rig.quit_firefox()
    shutil.copy(rig.profile / "sessionstore-backups/previous.jsonlz4", rig.profile / "sessionstore.jsonlz4")
    restart_and_check(rig, LAYOUT)


def test_update_while_running(rig):
    """Firefox stays open while the plugin is updated, and later reloaded."""
    rig.start_hyprland()
    rig.lay_out(LAYOUT)
    rig.wait_saved(LAYOUT)
    rig.install_plugin()
    layout = LAYOUT | {"Beta": "7"}
    rig.move({"Beta": "7"})
    rig.wait_saved(layout)
    assert rig.hyprctl("plugin", "unload", str(rig.plugin)).strip() == "ok"
    rig.open_window("Zeta")
    changes = {"Zeta": "5", "Alpha": "6"}
    rig.move(changes)
    rig.load_plugin()  # has to notice what happened in between
    layout |= changes
    rig.wait_saved(layout)
    rig.quit_firefox()
    restart_and_check(rig, layout)


def test_damaged_state_file(rig):
    rig.start_hyprland()
    rig.lay_out(LAYOUT)
    rig.wait_saved(LAYOUT)
    rig.exit_hyprland()
    rig.firefox_gone()
    good = rig.state.read_bytes()
    half_a_line = good[: good.rindex(b"\t")]
    rig.state.write_bytes(os.urandom(4096) + b"\ntoplevel\n\ntoplevel\tx\ty\tz\nsession\t99999999999999999999\ta\n" + good + half_a_line.splitlines()[-1])
    rig.start_hyprland()
    restart_and_check(rig, LAYOUT)
    rig.exit_hyprland()
    rig.firefox_gone()
    rig.state.write_bytes(b"")
    rig.start_hyprland()
    rig.start_firefox()
    assert set(rig.places(LAYOUT).values()) == {rig.active_workspace()}


def test_expiry(rig):
    rig.start_hyprland()
    rig.lay_out({"Alpha": "3"})
    rig.wait_saved({"Alpha": "3"})
    rig.exit_hyprland()
    rig.firefox_gone()
    old, recent = str(int(time.time()) - 91 * 86400), str(int(time.time()) - 89 * 86400)
    records = [line.split("\t") for line in rig.state.read_text().splitlines()]
    for record in records:
        record[1] = recent
    records.append(["toplevel", old, records[0][2], "abandoned", "5", ""])
    rig.state.write_text("".join("\t".join(record) + "\n" for record in records))
    rig.start_hyprland()
    restart_and_check(rig, {"Alpha": "3"})
    wait_for("the abandoned window to be forgotten", lambda: "abandoned" not in rig.stored())
    wait_for("the used records to be renewed", lambda: recent not in rig.state.read_text())


def test_protocol(rig):
    rig.start_hyprland()
    failures = []
    for scenario in subprocess.run([CLIENT], capture_output=True, text=True, check=True).stdout.split():
        result = subprocess.run([CLIENT, scenario], env=rig.env(WAYLAND_DISPLAY=rig.display()), capture_output=True, text=True, timeout=20)
        if result.returncode:
            failures.append(f"{scenario}: exit {result.returncode} {result.stdout.strip()} {result.stderr.strip()[-200:]}")
        rig.assert_alive()
    assert not failures, "\n    ".join(failures)


def control(rig, plugin, stock_gtk):
    """Without one of the pieces all windows must end up together, or the other tests prove nothing."""
    rig.start_hyprland(plugin=plugin)
    rig.lay_out(LAYOUT, stock_gtk)
    rig.quit_firefox()
    rig.start_firefox(stock_gtk=stock_gtk)
    assert set(rig.places(LAYOUT).values()) == {rig.active_workspace()}


def test_control_without_plugin(rig):
    control(rig, plugin=False, stock_gtk=False)


def test_control_stock_gtk(rig):
    control(rig, plugin=True, stock_gtk=True)


def run(name, test):
    started = time.monotonic()
    rig = Rig()
    error = None
    try:
        test(rig)
        rig.assert_alive()
    except Exception as e:  # reported below, together with the logs that are kept
        error = f"{type(e).__name__}: {e}"
    rig.close(keep=error is not None)
    print(f"{'FAIL' if error else 'ok  '} {name} ({time.monotonic() - started:.0f}s)" + (f"\n    {error}\n    logs: {rig.dir}" if error else ""), flush=True)
    return error is None


def main():
    tests = {n.removeprefix("test_"): t for n, t in globals().items() if n.startswith("test_")}
    if not GDK_DIR:
        # Without a separate GDK the installed one has to be new enough, and there is no old one to compare with.
        del tests["control_stock_gtk"]
    chosen = sys.argv[1:] or list(tests)
    with ThreadPoolExecutor(int(os.environ.get("JOBS", "4"))) as pool:
        results = list(pool.map(lambda n: run(n, tests[n]), chosen))
    print(f"{sum(results)} of {len(results)} passed")
    sys.exit(not all(results))


if __name__ == "__main__":
    main()
