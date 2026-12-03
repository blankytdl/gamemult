# File transfers: queue and bandwidth limits (WIP12e)

Settings > Transfers and bandwidth:
* **File transfers, total speed** (KB/s, 0 = unlimited): one limit shared by everything file-related, uploads and downloads together.
* **Each file at most**: a per-file limit on top of the total.
* **Downloads at the same time** (1-10, default 3): extra downloads show "Waiting in line" and start when one finishes or is paused.

Voice and screen sharing are never slowed down. Their traffic is counted against the total first, so a transfer only uses what is left; during a call the files may briefly stop if the total limit is small.

A slow sender never causes errors: if a request cannot be served for 8 seconds the other side shows "paused by <name>" and carries on by itself when bandwidth frees up.

Not yet available: a list of all transfers with priorities and per-file caps, cancelling a queued download, and keeping the queue across restarts (downloads you started still resume from where they were).
