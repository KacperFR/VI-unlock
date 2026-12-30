<p align="center">
  <img src="docs/banner.png" alt="VI-unlock" width="100%">
</p>

# VI-unlock
I made this because people were asking for it, FG-NG is probably better tho.?

Standalone AMD FSR 3.1 frame generation payload for **Grand Theft Auto VI** on jailbroken PS5 and PS5 Pro (**FW 14.00–14.42**).

Supports **GTA VI `01.003.001`** and **`01.000–01.002`** across all three title IDs (`PPSA38500`, `PPSA01547`, `PPSA29660`).

## What it does

- **Dual Frame Generators (FSR 3.1 & MOTION)** — live-switchable in the Web UI between **AMD FSR 3.1** (least GPU time) and **MOTION** (native motion-vector + depth warp), supporting `30→60` (60Hz / Base PS5), `40→120` (3x, 120Hz), `60→120` (2x, Pro 120Hz), or `Unlocked` native.
- **Auto 1080p scaling on Base PS5** — Base PS5 at stock `2560×1440` + FSR 3.1 compute dips to ~25→50 FPS (`39 ms`). `Auto` sets internal render to `1920×1080` on Base PS5 so it stays locked at `30→60 FPS`. Selectable in the Web UI (`Auto`, `1080p`, `1188p`, `1260p`, `1440p`).
- **Anti-Ghosting & Exact 4K UI Masks** — `Clean` anti-ghosting and native UI masking are enabled by default so character outlines and the minimap stay sharp.
- **Optional top-right HUD** — off by default. Clean anti-aliased sans-serif font, floating text (`30 + 30 → 60`) with adjustable backdrop opacity.
- **In-game GTA VI Settings tab + live overlay** — adds a native **VI-UNLOCK** tab inside GTA VI **Pause → Settings** (plus a live `L1 + R1 + D-Pad Down` overlay), synced two-way with the Web UI and `config.txt`.
- **Web UI + PS5 Media tab shortcut** — runs on `http://<PS5-IP>:6170` and registers a **VI-unlock** shortcut tile (`VIUL00001`) under the PS5 **Media** tab.
- **Benchmarking, Thermal Guard & logs** — record Avg FPS / 1% Low / peak temps in the browser, get a PS5 warning if CPU hits `82°C`, and download current or previous logs straight from the UI.

## Usage

1. Grab `VI-unlock_v*.elf` from [Releases](https://github.com/KacperFR/VI-unlock/releases/latest).
2. Send it to your PS5 (`elfldr` / payload sender on port `9021`) with `ShadowMountPlus` or `kraken-mount` running.
   - Sending a newer version automatically replaces the old daemon (no reboot needed).
3. Open **`http://<PS5-IP>:6170`** on your phone/PC, or launch **VI-unlock** from the PS5 **Media** tab.
4. Launch **GTA VI**.

## Notes & troubleshooting

- **If FSR 3.1 errors out on first launch:** close and restart GTA VI once. If it still fails, download the log from the Web UI (**Benchmark & logs → Download**) or grab `/data/vi-unlock/vi-unlock.log` (previous run: `/data/vi-unlock/vi-unlock-prev.log`) and open an [issue](https://github.com/KacperFR/VI-unlock/issues).
- **Retail discs (XOM):** encrypted retail eboots cannot be code-patched; VI-unlock detects this and stays in safe Data-Only mode. FSR 3.1 requires a decrypted FSELF / FPKG copy of GTA VI.
- **Config file:** `/data/vi-unlock/config.txt`.

## Credits & license

- Written by [KacperFR](https://github.com/KacperFR) under **GPL-3.0-or-later**.
- Credit to [ps5-fgng](https://github.com/Swordpdf/ps5-fgng) (GPL-3.0) for the PS5 FSR 3.1 core engine.
