# hypr-xdg-session

A Hyprland plugin that puts windows back on their workspaces when an app restarts.

Firefox can reopen all its windows after a restart, but on Wayland it cannot choose their
workspaces, so they all end up on the one that is active. The standard answer is the
[xdg-session-management](https://wayland.app/protocols/xdg-session-management-v1) protocol: the
app gives each window a lasting name, and the compositor remembers where that window was. GNOME
and KDE Plasma support it, Hyprland does not yet
([discussion](https://github.com/hyprwm/Hyprland/discussions/13981)). This plugin adds it.

- Windows open directly on their own workspace: nothing flashes by and the visible workspace
  does not change.
- Numbered, named and special workspaces, on any monitor.
- Survives a crash of the app and a restart of Hyprland.
- Nothing to configure, and nothing specific to one app: every app that uses the protocol works.

It restores the workspace and its monitor. It does not restore size, position or the order of
windows within a workspace, and it does not start apps.

## Requirements

- Hyprland 0.57
- For Firefox: version 162 or later, "Open previous windows and tabs" switched on, and a GTK3 with
  [this change](https://gitlab.gnome.org/GNOME/gtk/-/commit/edc9d508c3227d96de1e34aa3d5808a255f0e10b).
  It is not in GTK 3.24.52, the latest release; some distributions, such as Fedora, add it
  themselves. To check, this must find a match:

  ```sh
  grep xdg-toplevel-realized /usr/lib/libgdk-3.so.0
  ```

## Install

```sh
hyprpm add <address of this repository>
hyprpm enable hypr-xdg-session
```

and load the plugins when Hyprland starts, with `hyprpm reload -n` in your config.

Restart Firefox once. From then on it names its windows, and they return from the next restart.

## Good to know

- **Load the plugin before starting Firefox.** If Firefox runs even once without it, Firefox
  forgets the names of its windows, and they open on the active workspace one time. So after an
  update of Hyprland, run `hyprpm update` before starting Firefox.
- A remembered workspace wins from your window rules.
- Reloading the plugin while apps run is safe. A new version is used after Hyprland restarts.
- Places are kept in `~/.local/state/hypr-xdg-session/sessions.tsv`, and forgotten when they have
  not been used for 90 days.
- Remove the plugin once Hyprland supports the protocol itself.

## Development

`make` builds the plugin, `make check` runs the tests; see [tests/README.md](tests/README.md).

Inspired by my long-time frustration at Firefox not restoring its windows across workspaces correctly, written by AI (OmO + Claude Opus 5.6), and tested against real Firefox.
