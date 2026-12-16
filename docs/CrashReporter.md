<!-- SPDX-License-Identifier: MIT -->
# Crash reporter

`include/shimmy/crash.h` captures a crash, saves a report bundle and shows one report dialog that
every game shares. The descriptor brands it: `title`, `version`, `accent_rgb` and `issue_url`.

## Rules the capture path keeps

- **POSIX.** The signal handler runs on an alternate stack. It composes one record in a static
  buffer and writes it with `open`, `write` and `close`. Then it restores the previous handler and
  lets the signal continue, so core dumps, debuggers and other crash tools still work. It never
  forks, execs, allocates, locks, touches stdio or shows UI. Captured signals: `SIGSEGV`, `SIGBUS`,
  `SIGILL`, `SIGFPE`, `SIGABRT`.
- **Windows.** The unhandled exception filter writes the record with `CreateFileW` and `WriteFile`
  and returns. It never shows a dialog, waits on a process or loads a module. `abort()` is captured
  through a `SIGABRT` handler. A stack guarantee leaves room for the filter after a stack overflow.
- **Android.** The uncaught exception handler writes the record synchronously, then hands the
  exception to the previous handler. No timer and no Activity start sit in the crashing path.
  Native signals go through the POSIX handler into the same folder.
- **Headless.** `ShimmyCrashConfig.headless` is the only switch that suppresses the dialog. Shimmy
  never guesses it from `DISPLAY`, `WAYLAND_DISPLAY` or any other variable. A headless run still
  writes the bundle and prints its folder to stderr.

## Showing the report

| `present` | When the dialog shows |
|---|---|
| `SHIMMY_CRASH_PRESENT_NEXT_START` | The next start calls `shimmy_crash_check_pending` |
| `SHIMMY_CRASH_PRESENT_HELPER` | Install spawns a helper copy of the game binary. It blocks until the game process ends (pipe end of file on POSIX, process handle on Windows), then shows any pending record. No timer is involved. |

Even with the helper, call `shimmy_crash_check_pending` at start. It catches any record the helper
could not show, for example after the helper itself was killed.

## Bundles

Each crash becomes `<crash_dir>/<YYYYMMDD-HHMMSS>-<pid>/` with:

- `report.txt`: the readable report the dialog shows and Copy Report copies
- `crash.txt`: the raw `shimmy-crash-1` record
- `log-tail.txt`: the last 32 KiB of `ShimmyCrashConfig.log_path`, when set

Call `shimmy_crash_check_pending` before the game opens its log, so the tail is from the crashed run.

## The dialog

| Button | Desktop | Android |
|---|---|---|
| Copy Report | Wayland `wl_data_device`, X11 `CLIPBOARD`, Win32 clipboard | `ClipboardManager` |
| Open Folder | Portal `OpenDirectory`, then `xdg-open`, or the Explorer folder | Share Report: app storage is private, so the report goes to an app the player picks |
| Report Issue | Opens `issue_url` with the title and a short body filled in, and copies the full report | Same |
| Close | Closes | Closes |

Report Issue appears only when `issue_url` is set. Nothing leaves the machine unless the player
presses it.

On Linux the clipboard is served by the dialog window, as Wayland and X11 require. Text copied there
stays available after the dialog closes only when a clipboard manager runs, which every major
desktop ships.

## Start order

```c
int main(int argc, char **argv)
{
    int rc = shimmy_uninstall_main(&game, argc, argv);          /* --uninstall */
    if (rc >= 0)
        return rc;
    ShimmyPaths paths;
    shimmy_paths_resolve(&game, &paths, err, sizeof err);
    shimmy_paths_ensure(&paths, err, sizeof err);
    ShimmyCrashConfig crash = {&game, paths.crash_dir, log_path, SHIMMY_CRASH_PRESENT_HELPER, headless};
    rc = shimmy_crash_helper_main(argc, argv, &crash);          /* helper copy */
    if (rc >= 0)
        return rc;
    shimmy_crash_check_pending(&crash);                          /* last run */
    shimmy_crash_install(&crash, err, sizeof err);               /* this run */
    /* game */
}
```

On Android:

```java
ShimmyCrash.Info info = new ShimmyCrash.Info("example-game", "Example Game", "1.2.0", 0x2563EB,
    "https://example.org/owner/example-game/issues/new", false);
ShimmyCrash.install(context, info);
ShimmyCrash.showPendingIfAny(activity, info);
```

Pass `ShimmyCrash.crashDir(context)` to the native `ShimmyCrashConfig.crash_dir` so native and Java
crashes share one folder.

## Pure helpers

`shimmy_crash_parse_record`, `shimmy_crash_format_report`, `shimmy_crash_issue_title`,
`shimmy_crash_issue_link`, `shimmy_crash_bundle_name`, `shimmy_crash_signal_name` and
`shimmy_crash_exception_name` need no display and no crash. The tests use them directly.
