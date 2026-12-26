#!/usr/bin/env bash
# Builds the installed version of GTK3's libgdk plus one commit that Firefox needs to restore its
# windows to their workspaces, and makes the desktop's Firefox entry use it. See README.md.
set -euo pipefail

if ! command -v pacman >/dev/null; then
    echo "This script is for Arch Linux and distributions based on it." >&2
    exit 1
fi
for tool in git meson ninja cc curl; do
    command -v $tool >/dev/null || { echo "Missing: $tool. See README.md for what to install." >&2; exit 1; }
done

commit=edc9d508c3227d96de1e34aa3d5808a255f0e10b # "Allow to export xdg_toplevel from GdkWindowWayland"
target=$HOME/.local/lib/firefox-gdk

if grep -q xdg-toplevel-realized /usr/lib/libgdk-3.so.0; then
    echo "The installed GTK3 already has what Firefox needs; see README.md for removing this."
    exit
fi

version=$(pacman -Q gtk3 | sed -E 's/^gtk3 ([0-9]+:)?([^-]+)-.*/\2/')
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# Build tools that only this needs: unpack them here instead of installing them.
mkdir "$work/packages" "$work/tools"
pacman -Sp glib2-devel sassc libsass | grep -E '/(glib2-devel|sassc|libsass)-[^/]*$' | while read -r url; do
    file=$work/packages/${url##*/}
    curl -sSfL -o "$file" "$url"
    curl -sSfL -o "$file.sig" "$url.sig"
    pacman-key --verify "$file.sig" "$file" >/dev/null 2>&1 || { echo "Bad signature: $url" >&2; exit 1; }
    bsdtar -xf "$file" -C "$work/tools"
done
for tool in glib-mkenums glib-genmarshal gdbus-codegen sassc; do
    echo "$tool = '$work/tools/usr/bin/$tool'"
done | { echo '[binaries]'; cat; } >"$work/native.ini"
export PATH=$PATH:$work/tools/usr/bin LD_LIBRARY_PATH=$work/tools/usr/lib

echo "Building libgdk of GTK $version, this takes a minute."
git init -q "$work/gtk"
git -C "$work/gtk" remote add origin https://gitlab.gnome.org/GNOME/gtk.git
git -C "$work/gtk" fetch -q --depth 1 origin "refs/tags/$version"
git -C "$work/gtk" -c advice.detachedHead=false checkout -q FETCH_HEAD
git -C "$work/gtk" fetch -q --depth 2 origin "$commit"
git -C "$work/gtk" -c user.name=build -c user.email=build@localhost -c commit.gpgsign=false cherry-pick "$commit" >/dev/null

# The same backends as the distribution's build, because its libgtk is used with this libgdk.
meson setup "$work/build" "$work/gtk" --native-file "$work/native.ini" --buildtype=release \
    -Dx11_backend=true -Dwayland_backend=true -Dbroadway_backend=true \
    -Dintrospection=false -Ddemos=false -Dexamples=false -Dtests=false >"$work/log" 2>&1 || { tail -20 "$work/log"; exit 1; }
library=$(grep -oE '^build gdk/libgdk-3\.so\.[0-9.]+:' "$work/build/build.ninja" | sed 's/^build //; s/:$//')
nice ninja -C "$work/build" "$library" >"$work/log" 2>&1 || { tail -20 "$work/log"; exit 1; }

ln -s "${library##*/}" "$work/build/gdk/libgdk-3.so.0" 2>/dev/null || true
missing=$(LD_LIBRARY_PATH=$work/build/gdk ldd -r /usr/lib/libgtk-3.so.0 2>&1 | grep -E 'undefined|not found' || true)
if [ -n "$missing" ]; then
    echo "The result does not fit the installed GTK3: $missing" >&2
    exit 1
fi

# The launcher compares the full file name with the installed one, so keep it.
rm -rf "$target"
install -Dm755 "$work/build/$library" "$target/${library##*/}"
ln -s "${library##*/}" "$target/libgdk-3.so.0"

install -m755 "$(dirname "$0")/firefox" "$target/firefox"
mkdir -p ~/.local/share/applications
sed "s|^Exec=/usr/lib/firefox/firefox|Exec=$target/firefox|" /usr/share/applications/firefox.desktop >~/.local/share/applications/firefox.desktop
echo "Installed in $target. Firefox uses it the next time you start it from your launcher or dock."
