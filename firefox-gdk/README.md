# GTK workaround for Firefox on Arch Linux

To put its windows back, Firefox needs a change in GTK3 that is not in any GTK3 release yet. The next
release is expected in March 2027. Until then, this builds a private copy of one GTK library with the
change, for Firefox only. The GTK of your system is not touched.

It works on Arch Linux and distributions based on it, such as CachyOS, with Firefox from the
repositories.

## Do you need this?

```sh
grep xdg-toplevel-realized /usr/lib/libgdk-3.so.0
```

If this finds a match, your GTK has the change already and you do not need the workaround.

## Install

```sh
sudo pacman -S --needed base-devel git meson python-packaging wayland-protocols
git clone https://github.com/bvobart/hypr-xdg-session
hypr-xdg-session/firefox-gdk/install.sh
```

Then quit Firefox and start it from your launcher or dock. Starting `firefox` in a terminal skips the
workaround. To use it there too, start `~/.local/lib/firefox-gdk/firefox`.

You get a notification when GTK was updated and `install.sh` has to run again, and when GTK has the
change itself and you can remove the workaround.

## Remove

```sh
rm -r ~/.local/lib/firefox-gdk ~/.local/share/applications/firefox.desktop
```
