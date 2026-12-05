# Building on GitHub Actions

One workflow, `.github/workflows/build.yaml` (it replaces the old `build.yml`; every old job is still in it, unchanged). Everything it needs is installed by the file itself.

| Job | Runner | What it does |
|---|---|---|
| `server`, `compat`, `vlan`, `pkg` | ubuntu | Go relay server, compatibility layer, virtual-LAN core, packaging scripts |
| `mingw-wine` | ubuntu-24.04 | Windows executables cross-built with MinGW-w64 and tested under Wine (no chat) |
| `cmake-linux`, `transport-test` | ubuntu | C++ build against real GameNetworkingSockets, end-to-end service tests |
| `windows` | windows-latest | MSVC build of the service and UI, tests, **the Qt chat**, AVX1 checks, installer + portable zip. Artifact `gamelink-windows-x64` |
| `windows-x86` | windows-latest | optional 32-bit proof build |
| `chat-linux` | ubuntu-24.04 | the chat and all voice / share / settings / transfer / audio-enhancement / compat / endpoint tests (core under ASan+UBSan, Qt offscreen) |
| `gbe-live` | ubuntu-24.04 | the real Goldberg emulator carrying lobby + messages + P2P sockets between two processes; then a real already-patched game package over virtual networks (needs root; the second step is non-blocking) |

## Chat dependencies (Windows job)
Qt 6.7.3 MSVC kit + Multimedia (`install-qt-action`), OpenSSL dynamic via vcpkg (`x64-windows`, same C runtime as Qt), Opus 1.5.2 (pinned commit, AVX2 compiled out), libvpx 1.14.1 (`scripts/build-libvpx.sh`, tarball hash pinned in `scripts/libvpx.sha256`, AVX2/AVX-512 compiled out), MSYS2 only to run libvpx's configure. `scripts/build-chat-windows.cmd` builds, stages (windeployqt, DLLs) and checks every binary for AVX1 compatibility; `scripts/package-windows.sh` refuses to build an installer without the chat unless "skip_chat" was ticked.

## Running it
Push, open a pull request, or Actions > build > Run workflow. Tick **skip_chat** to build the core without the Qt chat (much faster). Artifacts appear on the run page.

## What has and has not been exercised
Linux parts of the chat build and tests, the Opus options, the libvpx script (MinGW cross build) and the GBE live tests were run in a Linux sandbox. **The Windows jobs (MSVC, Qt install action, vcpkg OpenSSL, Opus/libvpx MSVC builds, windeployqt staging, NSIS) have never run**: expect to fix small things on the first run. The workflow file itself is checked with `actionlint`. The hash of libvpx was recorded on first download (trust on first use).
