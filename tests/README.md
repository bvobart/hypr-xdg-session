# Tests

```sh
make check                          # everything
make check TESTS="crash protocol"   # only these
```

Each test starts its own nested Hyprland, with its own home directory, D-Bus and Firefox profile, so
your session and your Firefox are not touched. The nested Hyprlands are windows in your current
Wayland session; they close by themselves. `run.py` drives Firefox through quits, crashes and
logouts, `client.c` checks the protocol, including its errors.

| Variable | Meaning |
|---|---|
| `GDK_DIR` | Directory with a `libgdk-3.so.0` that has the change Firefox needs, if the installed one does not. With the [workaround](../firefox-gdk/README.md) that is `~/.local/lib/firefox-gdk`. Also enables the test that windows are *not* restored with the installed one |
| `FIREFOX` | Firefox binary, default `/usr/lib/firefox/firefox` |
| `JOBS` | Tests to run at the same time, default 4 |

The logs of a failed test are kept in the directory it prints.
