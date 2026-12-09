# Tester editions

A tester edition is the current release's app built with `TESTER=1` (branch `tester-edition`, first built from 1.0.11
plus Windows' Try Software Graphics). It's handed out in the Discord's #testers channel for Windows, Mac and Android.
Same app id, data folder and saves as the release, so a tester can switch back and forth. Settings → General shows
**Send Log** with the tester's code.

## What it sends

To the season server's `POST /reports/tester` (tools/rosters_hub_worker; nothing about the sender kept, 30 days):

| When | Which log |
| --- | --- |
| every start | the last run's log (`blitz.prev.log`), once; how a crash or a hang reaches us |
| Settings → General → Send Log | this run's log so far (toast: "Log sent. Your tester code: ...") |
| the graphics can't start ("New Blitz can't start here") | this run's log, before the box (waits up to 6 s) |

Each log starts `New Blitz tester log`, `code: <6 letters/digits>`, `why: ...`, then the crash report's summary (app,
system, graphics, Vulkan, any `[crash]` block, the first run's lines), then the log: its first 400 lines and as much
of its end as fits in 1 MB. Every line is cleaned like a crash report's (src/main/crash_report.cpp `scrub`): no home
folder or account name, no ROM or pak file names, no addresses. Never a ROM, save or settings file.

The code (`<app folder>/tester/code.txt`, made on the first run) is the only link between a log and a person, and only
because testers post it with their report.

## Reading them

    tools/tester_logs.sh               # the newest 200: id, code, why, app, system, size
    tools/tester_logs.sh ABC234        # one tester's
    tools/tester_logs.sh get <id>      # -> build/tester_logs/<id>.txt

## Building

    make BLITZ_CONTENT=public RELEASE=1 VERSION=<release> TESTER=1 app-modern win-modern android-modern

(build/tester/build.sh does this with the Android release key from the Keychain.) The build number is the branch's
commit count, a little above the release's, so a tester isn't told to "update" to the release it's built from. On
Android that also means going back to that same release needs an uninstall first (saves: Settings → Saves → Export
first); the next release installs over it.

## Where logs are by hand (the release too)

- Windows: `%LOCALAPPDATA%\Blitz2026Recompiled\blitz.log` (not the folder New Blitz.exe is in)
- Mac: `~/Library/Application Support/Blitz2026Recompiled/blitz.log`
- Any: Settings → General → Save Logs zips the logs into Downloads (a computer) or the app's folder (a phone)
