# GameLink WIP12 (PARTIAL) — handoff (updated through WIP13b, see §0h)

**Read this first.** This archive is a *work-in-progress* state between WIP11 and the full WIP12 described in
`GameLink-WIP11-remaining-features-handoff.md`. It is **not** the finished WIP12 and **no final verification phase was run**.
Everything below was tested on **Linux** (and, where stated, under **Wine**). **Nothing was run on real Windows hardware**,
the Windows Qt build script was never executed, and no two-PC test was done. Do not describe any item as "working on Windows".

## 0. WIP12b delta (applied after the partial snapshot above)
Build/packaging scripts and docs changed, plus the new Qt-free settings module (section 0b); **no existing C++ source was touched and nothing was built or run** (this session had no Qt, CMake, MinGW or Windows).
- `scripts/build-chat-windows.cmd` now takes a 4th argument `<VpxDir>` (needs `include\vpx\vp8cx.h`), passes it to CMake (`CMAKE_PREFIX_PATH`, `-DVPX_ROOT`), stages `vpx.dll` / `libvpx-1.dll` / `libvpx.dll` if present, checks the exe's imports for a vpx DLL, and includes it in the AVX1 check. A static libvpx needs no DLL.
- `social/ui/CMakeLists.txt`: libvpx lookup now accepts `vpx`, `vpxmd`, `vpxmt` and honours `VPX_ROOT` (cmake variable or environment).
- `scripts/package-windows.sh`: refuses to package if the chat exe imports a vpx DLL that is missing; vpx DLLs are included in the strict AVX1 check.
- `docs/TESTING.md`: Windows build command updated.
- **Still untested:** the edited .cmd syntax was only reviewed by eye (never run in cmd.exe); `bash -n` passes on the packaging script. Everything in section 3 below remains open except the libvpx script gap.

## 0b. WIP12b settings foundation (Qt-free, tested on Linux only)
New `social/core/settings_schema.{h,cpp}` + `social/core/tests/settings_test.cpp` (60 checks, ASan/UBSan clean; added to `scripts/run-linux-tests-wip12.sh`). It covers the data side of Section 9: `"version"` stamp and migration (v1 = WIP12 file, v2 adds an explicit `shareMaxRes`; a newer file is refused and never rewritten), validation/clamping of every known key, `ResetSection` / `ResetAllSettings` (removes keys so the loader defaults apply; `saved`, `peerVolume`, unknown keys stay), `ExportPreferences` / `ImportPreferences` (portable keys only; strict, all-or-nothing; a file can never plant a path, device id or window position), crash-safe `SaveSettingsFile` and `LoadSettingsFile` with `.bak` fallback.
**NOT wired in.** `NodeBackend::loadSettings/saveSettings` still use their own Qt code and a truncating write, and `SettingsDialog` has no categories, search, reset buttons or export/import UI. Wiring needs a Qt build (not available this session). Next step: have `loadSettings` call `LoadSettingsFile` + `MigrateSettings` + `NormalizeSettings`, `saveSettings` call `SaveSettingsFile`, add a schema test that every key the loader reads/writes is in `SettingsSchema()`, then the UI. Overlay `opacity`/`scale` are in a separate table (`kFrac`); keep both tables in step with `models.h`.

## 0c. WIP12c transfer queue core (Qt-free, tested on Linux only)
New `social/core/transfer_queue.{h,cpp}` + `tests/transfer_queue_test.cpp` (60 checks, ASan/UBSan clean, in `run-linux-tests-wip12.sh`): `TransferQueue` (add/pause/resume/cancel/retry, user priority then FIFO, `maxActive`, retry with 1/2/4 s backoff then Failed, persistence via `ToJson`/`FromJson` - reuse `SaveSettingsFile`/`SerializeSettings` to store it) and `TokenBucket` bandwidth limiting (global cap + per-transfer caps). Voice > share > bulk is implemented as: realtime bytes are never delayed, they are reported with `NoteRealtime()` and charged to the global cap first (debt bounded to 10 s of the cap), so bulk `Grant()`s shrink. **(Wired in WIP12e, see 0e.)** Originally `node_files.cpp` / `transfer.cpp` moved data unthrottled and unqueued; the real hook is to call `Grant()` before each chunk send/receive and `Progress()/Fail()` after, and call `NoteRealtime()` from the voice/share send path. Not thread-safe by design. No UI (list, pause buttons, cap fields) exists. Never tested with real transfers or over a real network.

## 1. What is implemented (and how it was checked)

| Area | State | Main files | Evidence (Linux unless noted) |
|---|---|---|---|
| **Voice, core** | Done in source | `social/core/media/*` (`mediacrypto`, `jitter`, `opuscodec`, `audiodsp`, `pcmconvert`, `voiceengine`), `social/core/node_call.cpp` | media/audio/pcm/voice/call tests, ASan+UBSan; voice+share engine also run under TSan once |
| **Voice, Qt layer + UI** | Done in source | `social/ui/voiceaudio.*`, `nodebackend.*` (voice section), `voiceview.*`, `chatlist.*`, `mainwindow.cpp` | `voicebackend_test`, `voiceui_test` (+ screenshots reviewed) |
| **Voice inside the room tree** | Done | `chatlist.*` (`RoomModel` is a real 2-level tree; child "Voice / In voice" row, Join pill), `mainwindow.cpp` | `voiceui_test` |
| **In-call mic/speaker selector, level meter, per-person volume, diagnostics, incoming-call prompt** | Done | `voiceview.cpp`, `backend.h`, `nodebackend.cpp` | `voicebackend_test`, `voiceui_test` |
| **Group-room picture** (one source of truth for list, header, call header) | Done | `social/core/node_roompic.cpp`, `chatstore.*`, `nodebackend.cpp`, `mainwindow.cpp`; minimal "New group…" dialog added (the Qt UI had no way to create groups) | `roompic_test`, `grouppic_test` |
| **Screen sharing** (VP8, streamer-owned size, hard maximum, no upscale, pause/resume, cursor, source picker, full-screen view) | Done in source | `social/core/media/{shareprofile,videocodec,videopacket,sharesender,capture*}`, `voiceengine.*` (video path), `nodebackend.cpp`, `voiceview.cpp`, `shareio.*` | `video_test`, `videopacket_test`, `share_test` (real UDP loopback, ASan/UBSan clean), `sharebackend_test`, `shareui_test` |
| **Windows capture (GDI)** | Done; *window-pixel capture not verified* | `social/core/media/capture_win.cpp` | `capture_test.exe` under **Wine**: monitor capture verified; window pixels need a real Windows run |
| **Cache limit + Clear cache** | Done | `blobstore.*`, `node_cache.cpp`, `settingsdialog.*`, `nodebackend.*` | `cache_test`, `cachenode_test`, `cachebackend_test` |
| **Win32 "Chat" tab (6th tab), embed lifecycle** | Done in source; **Wine only** | `gui/gamelink_gui.cpp`, `gui/ids.h`, `social/ui/main.cpp` (`--embed`, single-instance lock) | 143 native-window scenarios under **Wine** with a stand-in chat (`gui/tests/fake_chat.cpp`); the real Qt child window under Windows was **not** tested |
| **Overlays (two independent windows) + shortcut logic + key-capture UI** | Done in source; **no Windows test** | `social/ui/overlays.*`, `shortcut.*`, `hotkeys.*`, `overlaysettings.*`, service data in `social/core/service_link.*` | `overlay_test` (92), `shortcut_test`, `overlaydata_test` (offscreen). Win32 hit-testing (`WM_NCHITTEST`) and `RegisterHotKey` code compile-reviewed only |
| **Build / packaging scripts** | Written, **never run on Windows** | `scripts/build-chat-windows.cmd`, `scripts/package-windows.sh`, `installer/gamelink.nsi` | syntax-checked only. libvpx argument/staging added in WIP12b (see §0), still never run on Windows |

### Bugs found by the new tests (all fixed; each has a regression test)
- Leave → rejoin: the new join was ignored as a replay (message counter restarted). Counters are now monotonic.
- Viewer decode queue could drop a keyframe and show stale pictures silently. Now: overflow ⇒ drop the queue, wait for a keyframe, request one.
- Callbacks assigned after the engine started (data race). Rule: assign before `Start()` (backend and tests follow it).
- `Stop()` of the Windows capturer did not join a self-terminated thread (crash). Always joins now.
- Win32 control-ID collision between pages; a uniqueness check is part of the scenarios.
- Key-capture: a pressed modifier is treated as held on platforms that only report it via the key code.

### 1b. Regressions I introduced and then caught (important lessons)
- **A trailing `//` comment silently commented out the rest of a line** in several edits (no compiler error each time). Consequences found: profile-name changes stopped propagating and in-call device switching stopped (`setSettings`), and the share-quality menu button was not connected (`voiceview.cpp`). The WIP11 `nodebackend_test` (line 59) caught the first; a scan caught the second. Fixed. `scripts/check-swallowed-comments.py` now exists: **run it on every changed C++ file** (currently clean). A pure compile/test pass does NOT prove such lines still exist, so review diffs of edited long lines.
- The quality-menu button fix has no automated click test yet (the menu is modal): add one (e.g. trigger the connected slot through a test seam).

### Design decisions worth knowing
- Call identity = the chat room id (`CallId = hash(room)`); all call control is signed envelopes of type `call`; media keys are per pair via X25519 + HKDF, AES-256-GCM per datagram, 256-packet replay window, key regenerated whenever a link returns.
- Voice and video share one UDP socket bound **only** to the virtual-LAN address; video has its own paced queue and decode thread; the engine accepts video only from a peer that announced a share.
- Screen share codec: **VP8 (libvpx)** — BSD, real-time mode, MinGW-buildable, SIMD chosen at run time. Windows capture is native GDI (cursor control, window selection); non-Windows uses a `QScreen` fallback. `QScreenCapture` (Qt 6.5+) is **not** used (the sandbox had Qt 6.4.2).
- Existing "GameLink Chat" firewall rule is program-based and limited to the virtual subnet with no protocol/port restriction, so it already covers voice/video UDP. **No service test was added for that** (TODO).
- Overlays live in the chat process (they need Chat's avatars/call/presence). The old `gamelink-overlay.exe` is unchanged; if both are running they will fight for Ctrl+Shift+F10 (the new one reports the conflict and stays off).
- Gaming Overlay: friends/presence/invites come from the service `friends` command (online / in game / away only — the service has no Busy/Invisible), ping and direct/relay only from the session's own `peerList`. **No "Invite" button** (the service has no per-friend invite command). Join sends the service `join` request with the friend's invite; a password-protected session is reported with a pointer to the main window.
- Settings: `shareMaxRes` migrates to the user's old resolution (nothing silently changes); old settings files load with overlay defaults (both OFF, F10 / F9).

## 2. Test results (development snapshot, NOT the final test phase)
See `docs/WIP12-TEST-SNAPSHOT.txt` (output of `scripts/run-linux-tests-wip12.sh`, run on the packaged source) and the Wine results listed in `docs/TESTING.md` §WIP12.
Known pre-existing flaky check: `social/ui/tests/nodebackend_test.cpp:46` (`bAdded.size() == before + 2`) fails intermittently **on the untouched WIP11 source too**. It was not modified.

## 3. What is NOT done (complete remaining to-do list, in handoff order)

**Section 3 — voice**
- Optional audio enhancement (noise suppression, echo cancellation with the real speaker reference, AGC) and low-CPU option: **WIP13: written, never run or listened to** (see §0h-1). Needs tuning on recordings.
- Settings-page microphone test/meter button: **WIP13: written (Settings > Voice and audio), not compiled**.
- Bounded auto-reconnect *preference* in Settings: **WIP13: written, not compiled** (`callReconnectSec`, 0 = do not retry, else 5..300 s).
- RTT / direct-vs-relay in call diagnostics are N/A by design today (voice path does not measure RTT; chat layer does not know the route).
- Service test that the chat firewall rule covers UDP and is removed at session end: **WIP13: written, not run** (`service_host_test.cpp`, `firewall_test.cpp`).
- All real-hardware checks: microphone/speaker, device unplug/replug, two real PCs, three-party call, firewall scope, listeners closed at call end.

**Section 4 — screen share**
- Real Windows verification of window capture, monitor capture, DPI, multi-monitor, minimised/occluded windows.
- Exclude GameLink's own overlay/call windows from capture: **WIP13: written (`capturehide.*`), not compiled, not run on Windows**. Overlays always, every other chat window while sharing. A chat embedded in the Chat tab cannot be hidden (child of another process's window).
- "Hide GameLink notifications while sharing": **WIP13: consumer written** (`notifier.*`, new setting `notifications`, off by default). OS Do-Not-Disturb / Focus Assist integration is **not implemented**.
- Settings-dialog controls for default resolution/FPS/maximum/cursor/source: **WIP13: written, not compiled** (maximum, source, cursor, hide-notifications added; resolution/FPS already existed).
- libvpx for Windows (generic/SSE2/AVX1-safe build) + AVX1 check of the produced DLL/static lib: **WIP13: `scripts/build-libvpx.sh` written, never run; tarball SHA-256 not pinned** (set `VPX_SHA256` or run once with `GL_ALLOW_UNPINNED=1`).
- Qt 6.5+ `QScreenCapture` path (optional; native GDI + QScreen fallback exist).

**Section 5 — Win32 Chat tab**
- Run on real Windows: embedded sizing, keyboard focus (`AttachThreadInput`), DPI 100/125/150 %, mixed DPI, minimise/restore, real Qt `--embed` (validated parent, `WinId` re-parenting).
- Build and run the Windows Qt chat; installer install/upgrade/uninstall tests; confirm uninstall keeps identity/chat data.

**Section 6 — cache**: done; **WIP13: Settings-centre integration written (not compiled)**: the Settings dialog is now a centre with categories + search, the cache block is its "Cache" page (see §0h-3).

**Section 7 — Windows build/verify**
- Run `scripts/build-chat-windows.cmd` on Windows with Qt ≥ 6.5 (+ Multimedia), OpenSSL, Opus **and libvpx** (**add the libvpx path argument and DLL staging to the script and CMake find logic notes**; CMake already requires `libvpx`).
- Stage and verify all DLLs on a clean PC; strict AVX1 check of every produced exe/DLL (script hooks exist).
- Two-PC voice + screen share + firewall + session lifecycle test on the virtual LAN.

**Section 8**
- A. Goldberg compatibility reports, local DB, preflight, backups, verify/restore, operation log: **WIP13: core + service commands + Settings page written, not run** (§0h-4).
- B. Unified transfer queue (pause/resume/cancel/retry/priority, persistence), global and per-transfer bandwidth caps, scheduling that puts voice > screen share > bulk (voice/video prioritisation already exists inside the media path; file transfers are not yet throttled or queued).
- C. Endpoint manager and the network troubleshooting wizard: **WIP13: core + service commands + Settings pages written, not run** (§0h-5). No TLS client exists in the tree, so https endpoints cannot be checked until the Windows TLS probe is written.

**Section 9 — Settings & customization centre — partly done (WIP12e wiring + WIP13 centre layout, §0h-3)**
Only incremental pieces exist: cache usage + Clear cache, stable audio-device ids, an Overlays panel embedded in the existing dialog. Missing: categories/search/overview, per-section Reset and Reset all, versioned migration, Appearance, chat/privacy options, transfers/network/games sections, advanced/diagnostics, export/import of preferences.

**Section 10 — docs**: this file, `docs/TESTING.md` additions and the README note are written; the full rewrite of `SOCIAL-TAB.md`, `OVERLAY.md`, a Settings guide, and focused docs for compatibility, transfer queue and endpoints are **not** done.

**Section 11 — final verification**: the single mandatory final test phase has **not** been run. Still required: complete suites after the last code change, sanitizers across everything (TSan was run only on the voice/share engine tests), Windows native/CI builds, Wine as supplement only, AVX1 checks, manual two-PC checklist, exact commands/versions/counts per environment.

**Section 12 — packaging**: a final tested WIP12 ZIP must be produced only after §11.

## 4. How to continue
1. Linux: `scripts/run-linux-tests-wip12.sh` (set `SAN=` to skip sanitizers). Needs g++ 13+, cmake, ninja, Qt 6.4+ (Widgets, Multimedia), libopus, libvpx, OpenSSL dev packages.
2. Wine/Windows-GUI scenarios: see `docs/TESTING.md` (MinGW cross-build of `gamelink_uitest`, `gl_fake_service`, `gl_fake_chat`, `capture_test`).
3. Suggested order for the remaining work: (a) Windows build/verification of what exists (it de-risks everything), (b) libvpx build step, (c) Settings centre skeleton (so new controls have a home), (d) transfer queue + bandwidth caps, (e) endpoint manager + troubleshooting, (f) Goldberg compatibility/recovery, (g) optional audio DSP [written in WIP13, needs listening/tuning], (h) docs, (i) the final test phase, (j) package.

## 0d. WIP12e delta: "no server given" fix + settings wired in (NOT compiled with Qt, NOT run on Windows)
This session had g++ only (no Qt, OpenSSL, CMake). Checks done: `g++ -fsyntax-only` on `service_core.cpp`, `settings_test` (60/60), `scripts/check-settings-keys.py`, `check-swallowed-comments.py`. **The Qt files below were edited blind and still need a real build.**
- **Host with the built-in server + "Let friends join me" gave "no server given".** Cause: with the built-in server `servers[0]` is this PC's own loopback server, which was used as the friends/presence server; friend/presence calls with no server set returned the bare text "no server given". Now `host` accepts `friendsServer` (the GUI sends the first Settings server), falls back to the last server used, and if there is none it still hosts and adds a warning instead of failing. Presence/friends errors now say what to do ("no GameLink server is set: add one in Settings"). Files: `service/src/service_core.cpp`, `gui/gamelink_gui.cpp`. **No test added or run** (service_host_test needs OpenSSL); add one: host with no servers + announce, expect ok + warning, and with `friendsServer` expect presence sent to it. If the error persists, note the exact button/step: this is the only code path that produces the text.
- **Settings wired:** `NodeBackend::loadSettings` -> `LoadSettingsFile` + `MigrateSettings` + `NormalizeSettings`; `saveSettings` -> `SaveSettingsFile` (crash-safe, `.bak`); a file from a newer version is used read-only and never rewritten. New `resetSettings(section)`, `exportPreferences()`, `importPreferences()` on `ChatBackend`/`NodeBackend`; Settings dialog has a "MANAGE SETTINGS" block (reset section, reset all, export, import). `social/ui/CMakeLists.txt` now builds `settings_schema.cpp`. `scripts/check-settings-keys.py` (in the Linux runner) fails if the loader/saver and the schema disagree.
- **Still missing from Section 9:** categories/search/overview layout, Appearance, privacy, transfers/network/games sections, advanced/diagnostics, a Qt test for reset/export/import (`nodebackend_test` additions), the dialog does not refresh in place after a reset (it closes).

## 0e. WIP12e delta 2: transfer queue + bandwidth wired in, voice/share charged first, chat auto-start
Tested on Linux (this session had g++ and a locally unpacked libssl-dev, no Qt/opus/vpx/Windows): `transfer_queue_test` 71/71 (ASan/UBSan), `settings_test` 64/64, `net_test` 132/132 (118 old + 14 new, ASan/UBSan; a mutation run with the cap, queue limit and realtime charge disabled makes the matching checks fail), `cachenode_test` 20/20, `roompic_test` 21/21. **Not compiled:** all Qt files (`nodebackend.*`, `settingsdialog.*`, `messageview.cpp`, `models.h`, `backend.h`), `voiceengine.cpp` (syntax-checked only), `gui/gamelink_gui.cpp` (Win32, no MinGW here). `voice_test`/`share_test`/`call_test` were NOT re-run (need opus/vpx headers).
- **Queue in `Node`** (`node.h`, `node_files.cpp`): one `TransferQueue q_`. Downloads: `Download()` adds a Queued item and `StartQueued()` starts it when a slot is free (`maxDownloads`, default 3; pause frees a slot; resume re-queues). Requests are paced: `PumpTransfers` asks `AllowBytes`, passes `Transfer::Pump(now, maxNew)` the allowed count, then `Debit`s. Uploads: `ServePiece` serves a request only when `AllowBytes` > 0; otherwise it waits in `deferred_` (re-tried every 200 ms tick). After 8 s of waiting the asker gets `rej paused` (no strike) and later `state paused=false`, so a slow sender is never banned (tested). Transfers restored after a restart join the queue lazily.
- **Caps:** `SetBandwidth(total, perTransfer, maxDownloads)`; the total cap is ONE bucket shared by uploads, downloads and realtime (both directions count against it). Pieces may overshoot by one piece (`TokenBucket::Debit` allows 10 s + 4 MB of debt), so the average rate holds. `TransferQueue` changes: enum renamed `QState` (clashed with `transfer.h` `TState`), `AddActive`, `AllowBytes`, `Debit`, `SetMaxActive`; `maxActive` now limits downloads only.
- **Voice/share first:** `VoiceEngine::onSent` (set before `Start()`) -> `Node::NoteRealtimeBytes` (lock-free) -> charged to the cap on the next tick, so files only get what is left.
- **Settings:** new "transfers" section (`bwTotalKBps`, `bwPerFileKBps`, `maxDownloads`), Settings dialog block "TRANSFERS AND BANDWIDTH", included in reset/export/import. File cards show "Waiting in line" for queued downloads (`Attachment::queued`).
- **Chat auto-start:** `gui/gamelink_gui.cpp` starts the embedded chat in the background once a session is `hosting`/`joined` (same start path as the tab), so calls, invites and the overlays work without opening the tab first. Set env `GL_NO_AUTOCHAT=1` to disable. **The 143 Wine scenarios were NOT re-run**; any scenario that reaches a hosting/joined fake-service state without expecting a chat launch (`g_chatLaunches`) needs `GL_NO_AUTOCHAT=1` or an updated expectation.
- **Still not done:** queue persistence (`ToJson/FromJson` unused; restart resume still uses `sets.json` + piece maps), a transfer list/priority/cap UI per file, a way to cancel a queued download from its card, per-direction caps, UI test for the queued card, everything in section 3 that was already open (Windows verification, endpoint manager, Goldberg compatibility, optional audio DSP, final verification phase).

## 0f. WIP12f Qt build + Goldberg live check (this session had a real Qt: conda-forge Qt 6.12.1 + Multimedia, libopus, libvpx, OpenSSL headers)
- **Qt now builds and runs.** `cmake -S social/ui -B build -G Ninja -DCMAKE_PREFIX_PATH=<qt>`: all 400 build steps compiled with 0 errors on Qt **6.12.1** (the handoff's Qt 6.4.2 is older; both should work). Everything I edited blind in WIP12e compiled first time except one test missing `#include <QElapsedTimer>` (newer Qt no longer pulls it in). Offscreen results: shortcut 27, cachebackend 20, voicebackend 42, voiceui 34, grouppic 24, sharebackend 43, shareui 39, overlay 92, nodebackend 41, new **settingsbackend_test 43**.
- **The "known flaky" `nodebackend_test` check is fixed.** Cause was in the test, not the product: B's own reply message raised `messageAdded` late and was counted as a third message (`before + 2` never matched). It now counts the two attachment messages (6/6 runs pass; it failed ~50 % before).
- **New Qt test `settingsbackend_test`**: persistence, clamping on load, a WIP12 file without a version, a newer-version file stays byte-for-byte untouched, reset section / reset all (keys are removed, not zeroed: `reloadSettingsApplying` no longer re-saves), export / import (no paths, device ids or saved items; out-of-range import refused whole; `name` IS a portable preference by design), the dialog's transfer controls and reset button, and a **real two-backend transfer**: 300 KB/s cap really takes > 3 s for 1.4 MB, one download slot queues the second file, tapping a queued card takes it out of the line, both files arrive intact.
- **Share-quality menu button test added** (`shareui_test`): opens the real popup, picks an entry with the keyboard, checks the setting changed; a mutation run (button disconnected) fails it, as the WIP12 regression would have.
- **Tap a queued download card** = leave the line; tap again = rejoin (`NodeBackend::togglePause`, `mainwindow.cpp`).
- **Goldberg/GBE live check** (see `docs/STEAMWORKS-COMPAT.md`): `compat/tests/gbe_live/run.sh` PASS; `compat_test` 97/97 with the REAL Windows DLLs from the pinned release (SHA-256 verified; `scripts/fetch-gbe.sh` needs `7z`, which was missing here, so the DLLs were extracted with conda's 7z). **Not** run: Windows DLLs, a real game, two PCs over the virtual LAN.
- Still open: everything in section 3 that needs Windows or hardware, the Wine scenarios (auto-start chat change), queue persistence, a transfer list UI, endpoint manager, Goldberg compatibility reports/backups, optional audio DSP, the final verification phase.

## 0g. WIP12i: adopt mode for games that already run Goldberg + virtual-network live test (this session: g++, OpenSSL headers, conda Qt, network namespaces as root)
- **Request:** automatically set the emulator's Steam name/ID to GameLink's, recognise the structure of a real already-patched game (Plugins.zip: Unity, `Game_Data/Plugins/x86_64`, `Steam_Settings`, `UserData/7/<appid>`), apply everything automatically, and work over P2P/VLAN.
- **Code:** `compat/include/gl/compat.h`, `compat/src/compat.cpp` (`Target`, `GameScan::targets/adoptable/layout`, `Adopt()`, `IniSet/IniGet`, case-insensitive settings lookup, manifest `mode`), `service/src/service_core.cpp` (`PrepareGame`: adoptable games are no longer refused, bundled GBE files not needed, setup logged). Design and behaviour: `docs/STEAMWORKS-COMPAT.md` section "Adopt mode".
- **Tests (all run here):** `compat_test` 155/155 under ASan/UBSan (58 new; three mutations each caught), `service_host_test` 54/54 (11 new), `games_test` 22/22, `gbe_live/run.sh` PASS (now uses the local `steam_settings`), `gbe_live/vlan_live.py` PASS (direct + routed) with control failing as expected, using the real Plugins.zip package configured by GameLink's own adopt code.
- **Correction of an earlier note:** a local `steam_settings/configs.user.ini` IS read by the emulator; my first test config was wrong (invalid IDs, `local_save_path`). Also learned: the emulator sends `custom_broadcasts.txt` entries only if it finds a broadcast-capable network interface (the real Windows adapter has one; my first namespace rig had none).
- **Not verified:** the Windows DLL running (only Linux build executed), a real game, the real Wintun adapter and GameLink's actual P2P/relay transport carrying the emulator's traffic between two PCs, AVX1-only CPUs. Steam-account change moves cloud saves by COPY; behaviour for games that keep saves elsewhere (e.g. `local_save_path`) is not handled. Foreign emulators are detected only by a few marker strings (SmartSteamEmu, steam_emu.ini, ALI213).
- Re-run: `python3 compat/tests/gbe_live/vlan_live.py` (set `PLUGINS_DIR` to a real `Plugins` folder; `SSL_INC`/`SSL_LIB` if OpenSSL is not in the default paths).


## 0h. WIP13 / WIP13b delta (two sessions): NOTHING BELOW WAS RUN
Both sessions had **no Qt, no Windows, no network and were told not to run tests.** Only these static checks were made: `g++ -fsyntax-only` on the Qt-free files and on `service_core.cpp` (with `service/tests/stub`), `scripts/check-settings-keys.py` (23 top-level keys), `scripts/check-swallowed-comments.py`, `bash -n` on shell scripts. **The Qt files (settings dialog, managepages, notifier, capturehide, voiceaudio) were not even syntax-checked.** Treat the first build as the first test. Every test below was written, none executed.

### 0h-1 Voice enhancement, mic test, reconnect (Section 3)
- `social/core/media/audioenhance.{h,cpp}` (Qt-free): 80 Hz high-pass + adaptive-floor downward expander (steady noise only, not a neural denoiser); AGC (target about -20 dBFS, +12/-6 dB, soft limiter); echo cancellation = 128 ms NLMS at 16 kHz with Geigel double-talk freeze, divergence reset and a mild residual suppressor. Voice band only (below about 4-5 kHz). While it runs the microphone is delayed by 0.1 ms (`kEchoLag`). Low CPU = echo cancellation off + `VoiceEncoder::SetComplexity(2)` via `VoiceEngine::SetLowCpu`.
- Owned by `AudioWorker` (`voiceaudio.*`): it holds both microphone and speaker, so `FeedReference()` gets the real playback frames and the mic test is enhanced too. Config goes through `setEnhancement()` (mutex-protected, applied on the audio thread); `Reset()` on device (re)open.
- Settings keys (section "voice", all default off): `audioNs`, `audioAec`, `audioAgc`, `audioLowCpu`; `callReconnectSec` (default 30, 0..300, 0 = do not retry, 1..4 are raised to 5 by `normalizeReconnect`) -> `Node::SetCallReconnect` (`node.h`, `node_call.cpp`). Loader/saver/`setSettings` in `nodebackend.cpp`, fields in `models.h`.
- Settings UI (`settingsdialog.cpp`): "Voice and audio" page: Test microphone + level bar (device and enhancement choices act live while testing; Cancel restores the saved values in `done()`), enhancement check boxes (Low CPU disables the echo box), reconnect check box + seconds.
- **DSP bug found while writing the test (fixed, unverified):** the 16 kHz echo estimate was about 5 samples out of time with the microphone (centred 5-tap decimator). `EchoOut()` now delays the mic by 5 samples and interpolates the estimate at the true times.
- **Unverified guesses to tune on recordings:** NLMS step 0.25, 128 ms span, Geigel ratio 0.5, residual gain 0.4 (applies only while ERLE < 10 dB), noise-floor creep 1.0006, hang time 100 ms, AGC time constants.
- `social/core/tests/audioenhance_test.cpp` (synthetic signals: pass-through, noise reduction, AGC limits, 80 ms echo with an ERLE > 12 dB target, double-talk survival, extremes, Reset). In `scripts/run-linux-tests-wip12.sh`. A pass would say nothing about how it sounds.

### 0h-2 Screen share (Section 4)
- `social/ui/capturehide.{h,cpp}`: `SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE)`, only on Windows 10 build 19041+ (`RtlGetVersion`; never falls back to `WDA_MONITOR`). `CaptureGuard` (application-wide event filter, installed by `MainWindow` and the overlays): overlays always excluded, every other top-level window of the chat process while WE share (`shareChanged` -> `setSharing`). **Limits:** an embedded chat window (child of the GUI process's window) cannot be changed from the chat process; the old `gamelink-overlay.exe` is untouched.
- `social/ui/notifier.{h,cpp}`: desktop notifications (messages, incoming calls), setting `notifications` (default off), judged by `Notifier::judge` (off / own message / hidden while sharing / window active / show). Held-back ones are dropped, not queued. No Focus Assist integration.
- Settings > Screen share: maximum resolution, start-with source (list from `shareSources()`), cursor, hide-notifications. `setSettings` now applies a changed ceiling/cursor to a running share.
- `scripts/build-libvpx.sh` (static, `--disable-avx2 --disable-avx512`, runtime CPU detect for SSE/AVX1, then `check-cpu-features.sh --strict`). `check-cpu-features.sh` got `GL_DISPATCH_ALLOW` (set to `'^$'` for libvpx so a function merely named `*_avx2` cannot hide a real AVX2 instruction). `build-mingw-deps.sh` prints a hint when libvpx is missing. **Never run; tarball hash unpinned.**
- Not done: QScreenCapture path (optional), all real-Windows verification.

### 0h-3 Settings centre (Sections 6 and 9)
`SettingsDialog` is now a centre: category list + search box (matches page names, hand-written keywords and every label/check box/button text) + one scrollable page per category: Profile, Downloads and chat, Cache, Transfers, Overlays, Servers, Network check, Compatibility, Screen share, Voice and audio, Manage settings. `showCategory(title)`, `categories()`. `cachebackend_test.cpp` now calls `dlg.showCategory("Cache")` (only one category is visible at a time). **The UI screenshot (`main.cpp` shot 7) will look different; there is no overview page, no Appearance/privacy pages.** The page lambda reassigns `lay`; lambdas that capture it must be checked on the first build.

### 0h-4 Compatibility manager (Section 8A)
- `compat/include/gl/compat_manage.h`, `compat/src/compat_manage.cpp`, plus `VerifyInstall/CreateBackup/ListBackups/RestoreBackup` appended to `compat.cpp` (they need the private record format): `RunPreflight` (blocks: no folder, anti-cheat, other emulator, no steam_api dll, unknown arch, no matching bundled GBE dll, folder not writable, too little disk; warns: interrupted, game updated, unknown AppID), `VerifyInstall` (read-only), settings snapshots in `<game>/.gamelink/backups` (newest 5 kept, every hash verified before a restore writes anything, only files the record says GameLink created), `BuildReport`/`ReportToJson` (redaction of user paths), `CompatDb` (atomic JSON, corrupt file moved to `.bad`), `OpLog` (JSON lines, one rotated generation).
- Test `compat/tests/compat_manage_test.cpp` (target `compat_manage_test`, also in the run script). Original game DLLs were already backed up by `Install` (`.gamelink-orig`); snapshots cover only the settings text files.

### 0h-5 Endpoint manager and network check (Section 8C)
- `transport/include/gl/endpoints.h`, `transport/src/endpoints.cpp`: validation (host:port; update URLs https, plain http only for loopback; no user:pass@, no `?`/`#`), `EndpointStore` (max 32, duplicates by name/address, address change clears the pin, atomic save), `SecretStore` (`ProtectedSecretStore` wraps with the identity `IdentityProtector` = DPAPI in the service; refuses to store without a protector unless `allowPlaintext`; secrets never in the list or exports), `ReviewPin`/`AcceptPin` (a pin is only ever set by `AcceptPin`; a changed certificate is a mismatch and is never auto-accepted), `CheckEndpoint` with injected `Probes`. **There is no TLS client in this tree:** `DefaultProbes()` is plain-HTTP reachability only; https endpoints report "unknown" until the Windows layer supplies `tlsPin` (WinHTTP).
- `transport/include/gl/netdiag.h`, `transport/src/netdiag.cpp`: `RunChecks` (read-only: adapter, CGNAT, session adapter, chat firewall rule, media port, servers, clock skew), `RepairSession` (one repair, `firewall-chat`; needs `consent == true`, journaled so undo survives a restart, refuses to claim a rule it did not create, undoes only what it did), `RedactText`/`ExportReport` (user names, public IPv4 last octet, MACs, 64-hex keys). Test `transport/tests/endpoints_test.cpp` (target `endpoints_test`, in the run script).

### 0h-6 Service commands and chat pages (wiring of 0h-4/5)
- `ServiceOptions` (new, all off when empty): `compatDbFile`, `opLogFile`, `endpointsFile`, `secretsFile`, `repairJournalFile`, `secretProtector`, `allowPlainSecrets`, `endpointProbes`, `localAddresses`, `canBindUdp`, `mediaPort`. `svc_windows.cpp` fills the files, the DPAPI protector and `LocalAddresses()` (GetAdaptersAddresses). **`canBindUdp` and a server-clock source are not provided, so the media-port and clock checks do not run.**
- New commands (end of `service_core.cpp`): `compat_report|verify|backup|backups|restore_backup|db|log` (game folders are read/written as the calling user; backup/restore take `cmdMu_`); `endpoint_list|add|update|remove|secret|check|review|pin|export` (`pin` needs `confirm:true`, secrets are never logged or echoed); `net_check|report|repair|undo` (`repair` needs `consent:true`, default false). The repair uses the session's own `AddChatRule()/DropChatRule()`, so the rule is also removed at session end. CMake: `compat_manage.cpp`, `endpoints.cpp`, `netdiag.cpp` added to `service_host_test`, `gl_svc_peer`, `gamelink-svc`. **No service test exercises these commands yet.**
- Chat: `ChatBackend::serviceAvailable()/serviceRequest()` (non-pure; `NodeBackend` forwards to `serviceCall_`), `social/ui/managepages.{h,cpp}` (`EndpointsPage`, `NetCheckPage`, `CompatPage`); every call runs on a detached worker thread and is delivered on the GUI thread (the backend must outlive it). Pages show "needs the GameLink Windows service" without a service link. The repair dialog shows the service catalogue's own "will do / undo" text; a changed certificate is never offered as "accept".

### 0h-7 Firewall service test (Section 3)
`service/tests/service_host_test.cpp`: `Rig::LiveRule()` replays the fake netsh log; checks no `protocol=`/`localport=`/`remoteport=`, `dir=in`, `action=allow`, `enable=yes`, `remoteip=10.77.0.0/24`, and that no GameLink rule is live after `leave`. `vlan/tests/firewall_test.cpp`: `BuildAddRule` never narrows protocol/ports.

### 0h-8 Settings schema / test
New keys (23 top-level now): `audioNs`, `audioAec`, `audioAgc`, `audioLowCpu`, `callReconnectSec`, `notifications`. `settings_test.cpp` extended (defaults off/30, clamp 0..300, wrong-type bools dropped, reset of the voice section). `check-settings-keys.py` passes.

### 0h-9 Files changed in WIP13/13b (against WIP12f-partial)
New: `social/core/media/audioenhance.{h,cpp}`, `social/core/tests/audioenhance_test.cpp`, `social/ui/{capturehide,notifier,managepages}.{h,cpp}`, `compat/include/gl/compat_manage.h`, `compat/src/compat_manage.cpp`, `compat/tests/compat_manage_test.cpp`, `transport/include/gl/{endpoints,netdiag}.h`, `transport/src/{endpoints,netdiag}.cpp`, `transport/tests/endpoints_test.cpp`, `scripts/build-libvpx.sh`.
Edited: `CMakeLists.txt`, `social/ui/CMakeLists.txt`, `compat/src/compat.cpp`, `service/{include/gl/service_core.h,src/service_core.cpp,src/svc_windows.cpp,tests/service_host_test.cpp}`, `social/core/{node.h,node_call.cpp,settings_schema.cpp,tests/settings_test.cpp}`, `social/core/media/{opuscodec.*,voiceengine.*}`, `social/ui/{backend.h,models.h,nodebackend.*,mainwindow.*,overlays.cpp,settingsdialog.*,voiceaudio.*,tests/cachebackend_test.cpp}`, `vlan/tests/firewall_test.cpp`, `scripts/{build-mingw-deps.sh,check-cpu-features.sh,run-linux-tests-wip12.sh}`, this file.

### 0h-10 Most likely first-build breakages
1. `settingsdialog.cpp`: restructured constructor (`page()` lambda). Mic-test code assumes `ChatBackend::inputLevel`, `audioDevicesChanged`, `activeInputName()`, `voiceAvailable()`, `shareSources()` exist exactly as used.
2. `notifier.cpp` uses `Message::att->image/name`, `Message::senderName/outgoing`, `Room::group/title`, `ChatBackend::incomingCall(QString,QString)`: read once from the headers, never compiled.
3. `managepages.cpp`: `Json` helper API (`str(key,default)`, `num(key,default)`, `get`) as used elsewhere; `QMetaObject::invokeMethod(qApp, functor, Qt::QueuedConnection)`.
4. `voiceaudio.cpp`: `enh_` is used only on the audio thread; `enhWant_` under `mu_`.
5. The 143 Wine scenarios and the Qt suites were not re-run after any of this.

### 0h-11 Still not done after WIP13b
Real-Windows verification of everything above; Windows `canBindUdp`, server-clock and WinHTTP TLS-pin probes; a service-level test of the new commands; UI tests/screenshots for the new Settings pages; an overview page, Appearance and privacy pages; QScreenCapture; listening tests and tuning of the DSP; the final verification phase (§11) and packaging (§12).

## 0i. WIP13b patch integration and local checks (4 December 2026)
- Applied `gamelink-WIP13b.patch` to the WIP12i ZIP. The patch's Settings-dialog hunks expected a stack-page layout, but this ZIP already had the newer scroll/category layout; the WIP13 controls and category pages were ported into that existing design rather than replacing it. The WIP13 handoff section was appended after WIP12i as §0h.
- Integration fixes made while validating: endpoint exports now preserve `hasSecret:true` while omitting `secretRef`; the compatibility test fixture now supplies both required x64 and x86 GBE DLLs; `vlan/src/session.cpp` includes `<algorithm>` directly for its `std::find` use.
- CMake configuration succeeded with `GL_WITH_GNS=OFF`. Targeted Linux checks passed: `endpoints_test` (100 checks), `compat_manage_test` (49 checks, also passed under AddressSanitizer), `firewall_test` (41 checks), and `service_host_test` (58 checks). CTest reported all four selected tests passing.
- **Not verified here:** the Qt Settings/chat UI and full Windows build. Qt Widgets/Multimedia/Network, Opus and VPX development packages were not available in this runtime; consequently the GUI files were not compiled, and this is not a full-project build or full test-suite result. Windows capture, DPAPI, WinHTTP TLS and AVX1 packaging still require the documented Windows checks.
