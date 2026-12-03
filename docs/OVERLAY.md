# Overlay

`gamelink-overlay.exe`: a small always-on-top, click-through, never-focused window showing the session (state, address, members, ping, direct/relay). It reads the service's `status` over the control pipe. **Ctrl+Shift+F10** shows/hides it, **Ctrl+Shift+F11** quits; it hides itself when no session is active.

Design decision: it does **not** inject into the game or hook Direct3D/Vulkan. That means it cannot trigger anti-cheat, cannot crash a game, and needs no per-game work — and it also means it cannot draw over **exclusive fullscreen** (use borderless/windowed). A D3D11 in-process overlay would work over exclusive fullscreen but requires DLL injection; it is intentionally not implemented, and must never be enabled for anti-cheat games (GameLink already refuses to modify those).
Status: written and mingw-syntax-checked; never run on Windows.
