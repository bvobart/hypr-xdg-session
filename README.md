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

- **Firefox has to start after the plugin**, see below.
- A remembered workspace wins from your window rules.
- Places are kept in `~/.local/state/hypr-xdg-session/sessions.tsv`, and forgotten when they have
  not been used for 90 days.
- Remove the plugin once Hyprland supports the protocol itself.

## Updates, and starting Firefox too early

Firefox looks for the protocol only while it starts. If the plugin is not loaded at that moment,
Firefox does not name its windows during that whole run, and forgets the names it had. Its windows
then open on the active workspace. Loading the plugin afterwards does not change that for the
Firefox that is already running.

**Updating Hyprland or the plugin.** Run `hyprpm update` right after the update, before you log out.
Firefox can stay open: the loaded plugin keeps working, and the new one takes over when Hyprland
restarts. If you forgot, Hyprland starts without the plugin and `hyprpm` shows a notification. Run
`hyprpm update` then, before you start Firefox.

**Starting Firefox together with Hyprland.** Let it wait for the plugins: use
`hyprpm reload -n && firefox` as one command, not two separate ones. If the plugins cannot be loaded,
Firefox does not start, and `hyprpm` shows why.

**Firefox did start too early?** Either put the windows back by hand; they are remembered again
from the next start on, with the plugin loaded. Or, if you notice it right away, go back to the
session from before, which Firefox still has a copy of:

1. Quit Firefox, and do not start it again yet: the next start replaces that copy.
2. Load the plugin: `hyprpm update`, or `hyprpm reload` if it is up to date.
3. In the profile folder of Firefox (listed on `about:profiles`):

   ```sh
   cp sessionstore.jsonlz4 sessionstore.too-early.jsonlz4
   cp sessionstore-backups/previous.jsonlz4 sessionstore.jsonlz4
   ```

4. Start Firefox.

This brings back the windows and tabs of that earlier session, so not the tabs you opened since. If
Firefox crashed that time instead of quitting, the copy can be older.

## Development

How it works is described at the top of
[src/SessionManagement.hpp](src/SessionManagement.hpp), including what could be simpler inside
Hyprland itself.


`make` builds the plugin, `make check` runs the tests; see [tests/README.md](tests/README.md).

Inspired by my long-time frustration at Firefox not restoring its windows across workspaces correctly, written by AI (OmO + Claude Opus 5.6), and tested against real Firefox.
