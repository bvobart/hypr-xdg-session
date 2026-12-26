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
- Nothing to configure, and nothing specific to one app. Other apps that use the protocol should work
  too, but only Firefox has been tested.

It restores the workspace and its monitor. It does not restore size, position or the order of
windows within a workspace, and it does not start apps.

## Requirements

- Hyprland 0.57 or later. Tested with 0.57.2.

For Firefox also:

- Firefox 162 or later, with *Settings > General > Open previous windows and tabs* switched on.
- A GTK3 with [this change](https://gitlab.gnome.org/GNOME/gtk/-/commit/edc9d508c3227d96de1e34aa3d5808a255f0e10b),
  which is not in a GTK3 release yet. Some distributions, such as Fedora, add it themselves. You have it
  if this finds a match (the path differs per distribution):

  ```sh
  grep xdg-toplevel-realized /usr/lib/libgdk-3.so.0
  ```

  **On Arch Linux you do not have it yet.** Use the [workaround](firefox-gdk/README.md).

## Install

1. Install the plugin:

   ```sh
   hyprpm add https://github.com/bvobart/hypr-xdg-session
   hyprpm enable hypr-xdg-session
   hyprpm reload
   ```

2. Load your plugins when Hyprland starts, if you do not do that yet. In `hyprland.lua`:

   ```lua
   hl.on("hyprland.start", function()
       hl.exec_cmd("hyprpm reload -n")
   end)
   ```

3. Restart Firefox, and put your windows where you want them. From the next restart on they return
   there.

## Good to know

- **Start Firefox after the plugin.** If that went wrong, see
  [below](#firefox-started-before-the-plugin).
- A remembered workspace wins from your window rules.
- Places are kept in `~/.local/state/hypr-xdg-session/sessions.tsv`, and forgotten when they have
  not been used for 90 days.
- Remove the plugin once Hyprland supports the protocol itself.

## Updating

After an update of Hyprland or this plugin, run this before you log out. Firefox can stay open.

```sh
hyprpm update
```

The new version is used once Hyprland restarts.

Forgot it? Then Hyprland starts without the plugin. Run `hyprpm update` before you start Firefox.

## Starting Firefox automatically

Start it after the plugins, in one command:

```sh
hyprpm reload -n && firefox
```

## Firefox started before the plugin

All its windows are now on one workspace. Loading the plugin does not help a Firefox that is already
running, because it only looks for the plugin while it starts. There are two ways to fix it.

### Put the windows back by hand

1. Quit Firefox.
2. Load the plugin:

   ```sh
   hyprpm update
   ```

3. Start Firefox and move the windows to their workspaces. They are remembered from now on.

### Or go back to the previous session

This puts all windows back for you, but you lose the tabs you opened since. It only works as long as
you have not started Firefox again.

1. Open `about:profiles` in Firefox and copy the *Root Directory* of the profile that is in use.
2. Quit Firefox.
3. Load the plugin and put back the previous session:

   ```sh
   hyprpm update
   cd "<Root Directory>"
   cp sessionstore.jsonlz4 sessionstore.backup.jsonlz4
   cp sessionstore-backups/previous.jsonlz4 sessionstore.jsonlz4
   ```

4. Start Firefox.

Not the session you expected? Quit Firefox and copy `sessionstore.backup.jsonlz4` back over
`sessionstore.jsonlz4`.

## Development

How it works is described at the top of
[src/SessionManagement.hpp](src/SessionManagement.hpp), including what could be simpler inside
Hyprland itself.

`make` builds the plugin, `make check` runs the tests; see [tests/README.md](tests/README.md).

Inspired by my long-time frustration at Firefox not restoring its windows across workspaces correctly, written by AI (OmO + Claude Opus 5.6), and tested against real Firefox.
