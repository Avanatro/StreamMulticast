# StreamMulticast

> Multi-platform streaming for OBS Studio — **per-output bitrate**, **per-output orientation** (horizontal + vertical in parallel), free, open-source, no account, no cloud.

The features Aitum Multistream charges for, built right into OBS.

---

## What it does

Stream to multiple RTMP endpoints (Twitch, YouTube, Facebook, Kick, Trovo, custom) simultaneously from a single OBS instance, with **independent bitrate, encoder backend, and frame orientation per output**.

**Example** — a 10 Mbit/s upload pipe can power:

| Endpoint | Encoder | Bitrate | Audio | Orientation |
|---|---|---|---|---|
| Twitch primary | NVENC h.264 | 6000 kbit/s | 160 kbit/s | Source (16:9) |
| TikTok / Shorts | x264 (CPU) | 2500 kbit/s | 96 kbit/s | Vertical 1080×1920 |
| YouTube backup | NVENC h.264 | 4500 kbit/s | 128 kbit/s | Source (16:9) |

All three run **at the same time**, from the same OBS scene.

---

## Why another multistream tool?

| Tool | Per-output bitrate | Per-output orientation | Free | Open-source | Local only |
|---|---|---|---|---|---|
| `obs-multi-rtmp` | ❌ | ❌ | ✅ | ✅ | ✅ |
| Aitum Multistream | 💰 (Pro) | 💰 (Pro / separate canvas plugin) | partial | ❌ | ✅ |
| Restream / StreamYard / Castr | ✅ | ✅ | ❌ | ❌ | ❌ (cloud re-encode) |
| **StreamMulticast** | ✅ | ✅ (own editable vertical canvas) | ✅ | ✅ | ✅ |

---

## Features

### v1.0 — Core multistream
- **Multi-RTMP output** — N endpoints, no hard limit
- **Per-endpoint encoder + bitrate** — x264 / NVENC / QSV / AMF, video bitrate 500-25000 kbit/s, audio bitrate 64-320 kbit/s, keyframe interval 1-10 s
- **Live Health view** — per-output state, actual bitrate, dropped frames and uptime in a real-time grid inside the OBS dock (2 Hz polling)
- **Coexistence with OBS native streaming** — Twitch markers, replay buffer and recording stay untouched
- **Auto-reconnect in two layers** — when a live connection drops, libobs first retries by itself (up to 20 times: 2 s before the first retry, each wait about 1.5x longer than the one before, at most 15 minutes). If libobs gives up, or the very first connection attempt fails, the plugin's own backoff takes over: 1s / 2s / 5s / 10s / 30s / 60s, max 10 attempts before hard-fail. The attempt count starts again once a connection has been live for a minute (a connection that drops again at once keeps counting). The Health tab shows **Reconnecting** during both layers; a rejected stream key or an invalid server URL fails at once instead of retrying
- **Start/stop with OBS main stream** — optionally start and stop selected endpoints automatically together with OBS's main "Start Streaming" / "Stop Streaming" (checkbox in the endpoint dialog)
- **Pre-defined endpoint templates** — Twitch, YouTube, Facebook, Kick, Trovo, custom RTMP

### v1.0.5 — Per-output orientation
- **Vertical 1080×1920 (Letterbox)** — stream the same OBS scene to a TikTok / YouTube Shorts / Instagram Reels / Facebook Reels endpoint with a 9:16 frame (the horizontal canvas is letterboxed inside the vertical frame)
- Configurable per endpoint — horizontal + vertical run in parallel from the same OBS session
- Superseded in v1.1 by the editable vertical canvas (see below)

### v1.0.6 — One-click import from OBS
- **Import from OBS** button in the Endpoint dialog — reads server URL and stream key from your active OBS profile (whatever you've already connected via OBS's native "Connect Account" for Twitch / YouTube / Facebook / Kick / Trovo / Custom RTMP)
- No OAuth flow needed inside StreamMulticast — we piggyback on OBS's own connection
- Since v1.2 it asks the running OBS itself instead of reading config files (see v1.2 below)

### v1.0.7 — Stability & reliability release
- Fixed a UI freeze when deleting/editing an endpoint or exiting OBS while one of its servers had stopped responding — output teardown now runs on a dedicated background thread instead of blocking the dock
- Fixed config autosave silently stopping after the first save (a data-loss risk if OBS crashed before the next manual save)
- An invalid or rejected stream key now fails fast with a clear "Invalid stream key" error instead of retrying to reconnect forever
- Fixed the Health tab's uptime column, which previously always showed 0
- Internal thread-safety hardening around output start/stop/reconnect and health polling

### v1.1 — Vertical canvas & live monitoring
- **Own vertical canvas** — a plugin-owned `StreamMulticast Vertical` canvas with its own dock: live preview, scene list, scene items, transform editor (fit / fill / center), import of scenes from another canvas. Endpoints pick their video canvas in the endpoint dialog; the old framing modes are migrated automatically
- **Click-and-drag editing** in the vertical preview (snapping, resize handles, arrow-key nudging, undo) and **source editing** from the dock (properties, filters, interact, rename, add existing / new source)
- **Source locking** that shares the normal OBS scene item lock, and **copy transform** to the same source in other vertical scenes
- **Follow main scene** — the vertical canvas switches with the main program scene, with the same scene transition (incl. a vertical stinger video)
- **Safe-zone overlay** for TikTok / YouTube Shorts in the vertical preview (preview only, never in the stream)
- **Record the vertical canvas** to a file, plus a **vertical replay buffer** with "Save vertical clip" hotkeys
- **Live health alerts** — red rows, dock badge, optional sound and an obs-websocket vendor event on reconnects, failures, dropped frames and low bitrate
- **Reliability** — x264 fallback after repeated runtime encoder failures, duplicate stream target guard, autosave of vertical edits, staged install with rollback and config migration scripts
- **Optional build flag** for fetching a TikTok RTMP key via Streamlabs (unofficial, off by default, see below)

### What's new in v1.2
- **Start / Stop per endpoint** — every endpoint card has its own **Start** / **Stop** button that runs just that endpoint, with or without the OBS main stream (see [Usage](#usage))
- **Dynamic bitrate and Yield first, per endpoint** — in the endpoint dialog. **Dynamic bitrate** lets OBS lower this output's bitrate when its connection struggles. **Yield first** makes this endpoint lower its own bitrate before the main stream suffers: in steps of a fifth of the configured bitrate, never below half of it (and not below 500 kbit/s), whenever the main stream or this output is congested, and back up after 10 seconds of a clear connection. The two options exclude each other, and both need an encoder that can change its bitrate while live (the dialog tells you when yours cannot)
- **Create vertical scene from a main scene** — **Create vertical from main scene...** in the vertical dock's **Scenes** tab: pick a main scene and a layout (**Fit**, **Fill** or **Crop**) and get a new vertical scene named `V <main scene>` that shares the main scene's sources, laid out for 9:16
- **Multi-select and group move** in the vertical preview — Ctrl+click or a rubber band selects several items, and dragging or nudging moves them together
- **50-step undo** in the vertical editor — Ctrl+Z, including the Transform panel and the Sources tab's Transform menu
- **Link-gap flag** — the **Links** tab marks main scenes that have no vertical scene, or whose linked vertical scene is missing, with a warning icon and shows how many
- **Import from OBS asks the running OBS** — **Import from OBS** reads the stream service OBS has loaded right now, so a portable OBS or a second install is read correctly instead of the profile under `%APPDATA%`
- **Reconnect status in the Health tab** — **Reconnecting** also shows while libobs retries the connection itself (not only during the plugin's own backoff), and the bitrate readings stay sane across a reconnect (no negative or huge values)

## Not yet available (planned)

- **Reconnect counter** in the Health tab (the **Reconnects** column exists but always shows 0 for now)
- **Encoder sharing** between endpoints with identical settings
- **Drag-to-reorder** for endpoint cards
- Per-output **recording split**

---

## Requirements

- OBS Studio for Windows (x64). The plugin is built against OBS 31.1.1
- **Microsoft Visual C++ Redistributable 2015-2022 (x64), latest version** — required. The plugin is built with a recent Visual Studio toolset, so an outdated runtime can keep OBS from loading it. Install the current x64 package from [Microsoft](https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist) before the first start

---

## Installation (30 seconds)

1. Download the latest `StreamMulticast-v<version>-Windows-x64.zip` (e.g. `StreamMulticast-v1.2.0-Windows-x64.zip`) from the [Releases page](https://github.com/avanatro/StreamMulticast/releases)
2. Close OBS if it's running
3. Extract the ZIP into your OBS install — typically `C:\Program Files\obs-studio\` (the ZIP mirrors `obs-plugins\64bit\` and `data\obs-plugins\streammulticast\` so it merges cleanly)
4. Start OBS, then **View → Docks → Multistream**

That's it. Building from source is **only** for contributors who want to modify the code — see the [collapsed section at the bottom](#build-from-source-contributors-only).

---

## Usage

1. Open the **Multistream** dock (`View → Docks → Multistream`)
2. **Configure** tab → **+ Add Endpoint**
3. Either click **Import from OBS** to pull the server URL + stream key from your active OBS profile, OR pick a template and paste the stream key manually
4. Choose the **Video canvas**:
   - `Main canvas` — the normal OBS canvas, for your horizontal stream
   - `StreamMulticast Vertical` — the plugin-owned 9:16 canvas, for TikTok / Shorts / Reels endpoints (edit it in its own dock, see below). Any other canvas that OBS lists can be picked too
5. Pick encoder backend + bitrate
6. Decide how this endpoint starts. Tick **Start/stop with OBS main stream** to start and stop it automatically together with OBS's main "Start Streaming" / "Stop Streaming". Leave it off to run the endpoint yourself with the **Start** / **Stop** button on its card (the button works either way)
7. Save, then switch to the **Health** tab to watch all outputs live

**Parallel horizontal + vertical example:** add Endpoint 1 = Twitch (Main canvas, NVENC 6 Mbit), Endpoint 2 = TikTok (StreamMulticast Vertical canvas, x264 2.5 Mbit), tick **Start/stop with OBS main stream** on both → click OBS's native "Start Streaming" and both go live at once.

### Starting and stopping endpoints

- **Start / Stop button** (on each endpoint card) runs that endpoint on its own, whether or not the OBS main stream is running, and stops only that endpoint. The button is greyed out while the endpoint is switched off (**On** unchecked).
- **Start/stop with OBS main stream** means automatic start and stop with the main stream: OBS's "Start Streaming" starts every enabled endpoint that has it ticked, and "Stop Streaming" stops them. An endpoint without the tick keeps running until you stop it. Switching an endpoint on while the main stream is already streaming starts it at once if it has the tick.
- **No double streaming:** an endpoint is not started when its server and stream key are the same as those of a running endpoint or of the OBS main stream (while that is streaming). A message says which one it clashes with, and the log says so (names only, never the key). When the main stream starts while an endpoint you started by hand has the main stream's server and key, that endpoint is stopped, so the main stream wins.

Pair with [Stream Health Doctor](https://tools.avanatro.com/stream-health/) for deeper per-output telemetry in a separate browser window on a second monitor.

### Editing the vertical canvas in its preview

The **StreamMulticast Vertical** dock preview can be edited like the OBS main preview: click an item to select it (the Sources tab row follows, and selecting a row highlights the item), drag to move it (snaps to the canvas edges, the centre lines and other items' edges; hold **Ctrl** to move freely), drag a corner handle to resize with the aspect ratio kept (**Shift** = free) or an edge handle to resize one axis. **Ctrl+click** adds an item to the selection or removes it, and a drag that starts on empty canvas draws a rubber band that selects the items it covers (hold **Ctrl** to toggle instead of replace). Dragging a selected item moves the whole selection, and arrow keys nudge it; locked items stay where they are, and resize handles show only while exactly one item is selected. Arrow keys nudge by 1 px (**Shift** = 10 px), **Esc** cancels a running drag, **Ctrl+Z** undoes the last edit, up to 50 steps: a drag (a group drag is one step), a series of arrow nudges, and the Transform panel (**Apply**, **Fit**, **Fill**) and the Sources tab's **Transform** menu (**Fit to canvas**, **Fill canvas**, **Reset transform**, **Center horizontally**, **Center vertically**). There is no redo, switching the vertical scene or the scene collection clears the history, and the OBS undo history covers the main canvas only. **Delete** does nothing in this preview. Locked and hidden items cannot be clicked; rotation, alignment and crop are kept as they are (use the transform panel or OBS for those).

### Safe-zone overlay (TikTok / Shorts)

The combo box **Safe zone** above the vertical preview shades the areas that the TikTok or YouTube Shorts app covers with its own interface (title bar, caption and comments, the button column on the right) in translucent red and outlines the remaining safe rectangle with a thin dashed white line. Dragging an item in the preview snaps its edges to that rectangle (hold **Ctrl** to move freely). The overlay is drawn in the preview only: it is never part of the canvas, so it does not appear in the stream or in a recording. The choice is remembered per user (OBS user config, section `StreamMulticast`, key `SafeZoneProfile`).

**The numbers are approximate.** We found no official margins for TikTok LIVE or for organic Shorts. Both sets below are for a 1080x1920 frame and are scaled linearly to other canvas sizes. They live in one table in `src/core/SafeZone.cpp`:

| Profile | Top | Bottom | Left | Right | Source |
|---|---|---|---|---|---|
| TikTok (approx.) | 240 | 660 | 120 | 120 | TikTok's In-Feed Ads template (720x1280, scaled) as published by [socialync.io](https://socialync.io/tools/safe-zones/tiktok); the right-hand button column (x 900..1080, y 840..1260) is socialync.io's own measurement. Other tools give 160-254 top and 480-707 bottom, so check on your phone once. |
| Shorts (approx.) | 288 | 672 | 48 | 192 | Third-party figures from [socialync.io](https://www.socialync.io/tools/safe-zones/youtube-shorts) and [revid.ai](https://www.revid.ai/youtube-shorts-safe-zone), not verified against Google's page (Google publishes a reference image for vertical video ads only). Ad-oriented; organic Shorts may differ. |

### Editing sources from the vertical dock

The **Sources** tab and a right-click on an item (in the list or in the preview) offer **Properties...** (also a double-click on a row), **Filters...**, **Interact...** (browser sources and other interactive types), **Rename...**, **Lock / Unlock** and a **Transform** submenu (**Fit to canvas**, **Fill canvas**, **Reset transform**, **Center horizontally**, **Center vertically**). **Add source** has two entries: **Existing source...** and **New source...** (pick a type, name it, and its properties open). Sources are global in OBS: a source created here is a normal global OBS source (it is added to the vertical scene only, so the main window lists it under **Add > Existing**), and renaming or changing the properties or filters of a source that the main canvas also uses changes it there too (the rename dialog says so). Only the scene items of the vertical canvas are ever added, removed or moved.

### Locking sources in the vertical editor

Lock the sources of the vertical scenes so you cannot move them by accident. The lock is the normal OBS scene item lock, so it is saved in your scene collection and is the same one the OBS sources dock and obs-websocket (`SetSceneItemLocked`) use: lock an item there and the padlock in the **Sources** tab follows at once, and the other way round.

- **Padlock per row:** click the padlock at the right end of a row in the **Sources** tab to lock or unlock that item (tooltip **Lock** / **Unlock**). Right-click an item (in the list or in the preview) for **Lock** / **Unlock**, **Lock all items in this scene** and **Unlock all items in this scene**; a right-click on the empty part of the list offers the last two.
- **What a lock does:** a locked item can still be selected (click it, use its menu, open **Properties...** or **Filters...**) but it cannot be moved, resized, nudged or changed through the Transform panel (**Fit**, **Fill**, **Apply**). A locked item does not block clicks on an unlocked item beneath it. **Remove**, **Up** and **Down** in the Sources tab still work on locked items. Its selection outline is dimmer and dashed and has no handles, so you can see why dragging does nothing.
- **Copy transform:** **Transform > Copy transform to other vertical scenes** skips scenes where the item is locked and reports how many it skipped.

### Saving vertical edits

Vertical edits are saved to the scene collection about 2 s after each change (a continuous series of edits, such as a long drag, still saves at least every 10 s), so an OBS crash does not lose the layout of the vertical scenes. Nothing is saved while a scene collection loads or OBS shuts down; OBS saves on exit itself.

### Vertical replay buffer (clips)

The **Record** tab of the vertical dock has a **Vertical replay buffer** group. While it runs, the last **Length (s)** seconds (30 to 60, default 30) of the vertical canvas are kept in memory, capped at **Max memory (MB)** (64 to 2048, default 512; the tab shows the RAM this uses). With **Run with the main replay buffer** on (the default) it starts and stops together with the OBS replay buffer; **Start vertical replay buffer** runs it by hand. Two hotkeys in **Settings > Hotkeys** save a clip: **StreamMulticast: Save vertical clip** and **StreamMulticast: Save main + vertical clip** (also saves the OBS replay buffer when it runs). They have no default binding (Ctrl+Alt+V and Ctrl+Alt+X are free in the shipped profiles); the bindings are kept in `plugin_config/streammulticast/vertical-record.json`. A clip is an MP4 named `<date> <time>-<vertical scene>.mp4` (the scene active when you pressed the hotkey) in `E:\Videos\Clips\vertical` by default; an existing file is never overwritten, and a folder on drive C: is refused. Pressing save again while a clip is still being written queues one more clip and names the earlier one after the latest press (its time and scene); presses within a fraction of a second become a single clip. A clip still being written when the buffer stops keeps its temporary name `<date> Vertical replay.mp4`. The buffer uses its own encoder (NVENC HEVC CQP 20, x264 CRF 20 when NVENC is missing or refuses the session), so it adds one more NVENC session while it runs. Length, memory and folder apply at the next start.

### Live health alerts

When an endpoint goes **Reconnecting** or fails (**Error**), or while it is live and drops at least 2 % of its frames over the last 10 seconds (and at least 10 frames), or its bitrate stays below half of its current target for 15 seconds (the target follows dynamic bitrate and yield-first reductions), the **Health** tab shows it at once: the endpoint row turns red (the tooltip names the reason) and the tab title reads **Health (!)** for a warning or **Health (!!)** for a failed output. Drop and bitrate checks start 10 seconds after an endpoint went live. An alert goes away after the problem has been gone for 10 seconds, or immediately when you stop the endpoint.

Two options sit below the grid and are saved in `plugin_config/streammulticast/alerts.json`:

- **Play a sound on alerts** (off by default): plays the Windows "Exclamation" sound on this PC, at most once per 30 seconds.
- **Send alerts to obs-websocket (vendor event)** (on by default): each raise and each clear is sent as a vendor event, `vendorName` `streammulticast`, `eventType` `alert`, with `eventData` `{endpoint_id, endpoint_name, level ("warning" or "critical"), reason ("reconnecting", "failed", "dropped_frames" or "low_bitrate"), active (true on raise, false on clear), state}`. A client receives it only if it subscribed to the `Vendors` event category (event subscription bit `1 << 9`). The event never contains a server URL, stream key or token. Without obs-websocket (missing or disabled) the badge and the sound still work. Turning this option on or off affects only later raises and clears: an alert raised while it was off is not sent, and its clear is not sent if the option is turned off before the alert clears.

### Scene transitions on the vertical canvas

When the vertical canvas follows the main scene (**Links** tab), it uses the same scene transition as the main canvas by default: the same type, a copy of its settings and the same duration, started at the same moment as the main transition (a per-scene override transition and its duration are honoured; a quick transition uses the global duration because OBS does not expose the quick transition duration). **Transition:** in the Links tab picks **Follow main (default)**, **Cut** (always instant) or one named OBS transition. For a **Stinger**, the vertical canvas plays a vertical video: **Vertical stinger video** names it (it applies only to the stinger it was chosen for, shown below the field), or leave it empty (**(auto)**) to use `<stinger>-vertical.<ext>` or `stinger-vertical.<ext>` with the same extension next to the main stinger file (a separate-file track matte needs `<matte>-vertical.<ext>` the same way). Without a vertical file the vertical canvas fades over the stinger's transition point instead (OBS would stretch the 16:9 video), and the log says so once. The vertical transition's audio is muted in the mix by design: TikTok and the other vertical endpoints take their audio from the main mix, which already carries the main stinger (and alert) sounds, so the vertical canvas adding its own would play them twice. Its stinger never monitors either. Every OBS transition is prepared on the vertical canvas ahead of use, so a stinger is normally loaded before it plays; a switch within the short moment after a transition was added or edited can show the stinger before its video has loaded (the vertical canvas then changes scene without the stinger picture). **Set active** in the Scenes tab uses the same setting. The old "Wait for stinger transition point" option is gone.

### TikTok via Streamlabs (optional build flag)

> **Unofficial and off by default.** This uses an unofficial Streamlabs API (it identifies itself as Streamlabs Desktop). It may stop working at any time and may violate the Streamlabs or TikTok terms of service. Use it at your own risk. Release builds do not contain it.

Build with `-DSMULTI_STREAMLABS_TIKTOK=ON` to let a TikTok endpoint fetch its RTMP URL and stream key from Streamlabs every time it goes live, instead of pasting a fresh key by hand:

1. In the endpoint dialog set **Key source** to **Streamlabs TikTok** and connect your Streamlabs account. No separate generator program is needed:
   - **Log in with Streamlabs…** (recommended) opens the Streamlabs login in your web browser. The plugin waits for the browser to come back on a local address (`http://127.0.0.1:<random port>`, reachable only from this PC) and then exchanges the one-time login code for a token (PKCE, the same flow Streamlabs Desktop uses). The status shows `Waiting for login in your browser… (Cancel)`; **Cancel**, closing the dialog or 5 minutes without a login stop the wait.
   - **Use Streamlabs Desktop login** reads the login that Streamlabs Desktop already stored on this PC (`%APPDATA%\slobs-client\Local Storage\leveldb`, newest `.log`, read-only; Streamlabs Desktop may keep running).
   - **More → Import token from generator config…** still imports the `token` from the `config.json` of the *StreamLabs TikTok Stream Key Generator* (the file picker opens in your Downloads folder; picking the StreamMulticast config by mistake is refused with a hint).
2. Whichever way you connect, only the token is kept: it is stored encrypted for your Windows user (DPAPI) in `streamlabs_tiktok.bin` in the plugin config folder, never in `config.json`, never logged and never shown. The login code and secret are never logged either. **Disconnect** deletes the token.
3. The status line shows `Connected as @user — can go live: yes/no`. Set a title and search a category (or keep *Other*).
4. When the endpoint starts, the plugin starts a Streamlabs TikTok session, streams to the URL and key it returns (kept in memory for this session only) and ends the session when the endpoint stops, the main stream stops, the scene collection changes or OBS exits. A failed fetch only stops that endpoint and shows the error in the Health tab. A session left open by a crash is ended before the next start (only its id is kept, in `streamlabs_tiktok_session.txt`).

Saving a change to a live Streamlabs TikTok endpoint restarts it, so the TikTok LIVE is ended and a new one starts.

With the flag off (default) the plugin builds and behaves exactly as before; a TikTok endpoint then needs its server URL and stream key entered by hand.

---

## Build from source (contributors only)

> **You probably don't need this.** End users should use the pre-built ZIP from [Releases](https://github.com/avanatro/StreamMulticast/releases) — see [Installation](#installation-30-seconds) above. This section exists for people who want to modify the code, audit it, or build for an unsupported platform.

<details>
<summary><strong>Show build instructions</strong></summary>

### Prerequisites

If you already have these installed (typical for C++ developers), the first build takes ~5 minutes:

- **Visual Studio 2022** with *Desktop development with C++* workload
- **CMake 3.28+**
- **Qt 6.5+** (path-discoverable by CMake; obs-deps' Qt6 also works automatically)
- **Git**

If you're starting from scratch (no toolchain): allow ~2-3 h for downloads (VS workload ~5 GB, Qt ~1 GB, libobs build deps ~500 MB). Unattended Qt install via `pip install aqtinstall && aqt install-qt windows desktop 6.5.3 win64_msvc2019_64 --outputdir C:\Qt`.

### Build + install

```powershell
git clone https://github.com/avanatro/StreamMulticast.git
cd StreamMulticast
cmake --preset windows-x64                                  # downloads libobs deps on first run
cmake --build --preset windows-x64 --config RelWithDebInfo  # ~30 sec on warm cache
cmake --install build_x64 --config RelWithDebInfo --prefix "C:\Program Files\obs-studio"   # admin
```

Output: `build_x64\RelWithDebInfo\streammulticast.dll` (≈230 KB). The install step requires admin privileges.

### CI

GitHub Actions builds Windows-x64 on every push to `main` and produces release artifacts when you push a `v*` tag. See `.github/workflows/build-windows.yaml`.

The build runs as a two-variant matrix on the Streamlabs TikTok flag (`SMULTI_STREAMLABS_TIKTOK`):

- **OFF** (the shipped default): builds the plugin, runs the unit tests with `ctest`, and produces the release artifact.
- **ON**: a compile check of the opt-in Streamlabs TikTok path only. It is never published.

A separate secret-scan job (gitleaks) runs alongside the build, and the release job waits for both the build and the scan.

### Code signing

The Windows DLL is **not code-signed today**: no signing is configured in CI. Signing through the [SignPath Foundation](https://signpath.org/) (free for open-source projects) is a planned step, not a finished one. Until then, download only from the [Releases page](https://github.com/avanatro/StreamMulticast/releases) of this repository (releases do not currently publish checksums, so there is nothing further to compare) and expect Windows SmartScreen to warn about an unknown publisher.

</details>

---

## Architecture

Native C++17 plugin against `libobs`, Qt 6 for the dock. Single-source / multi-encoder design: the OBS main video mix is tapped once, then N parallel `obs_encoder_t` instances feed N parallel `obs_output_t` RTMP outputs. Per-endpoint bitrate, audio bitrate, encoder backend and video canvas are independent.

Each endpoint is bound to a video canvas. At start the plugin resolves the chosen canvas, takes its video, and attaches the endpoint's encoder to it; it does not rescale the frame. An endpoint on the main canvas streams the main canvas at its native resolution. An endpoint on the plugin-owned `StreamMulticast Vertical` canvas (9:16) streams that canvas, which you lay out yourself in its dock. If the chosen canvas no longer exists, the endpoint refuses to start and the Health tab shows the reason; if the canvas is removed while live, the endpoint stops without reconnecting.

Threading: a background `HealthSampler` thread polls each output at 2 Hz; the Qt UI reads thread-safe snapshots on the main thread (Qt::QueuedConnection).

```
src/
├── plugin-main.cpp        Plugin entry, frontend-event handler, dock registration
├── plugin-support.{c,h}   obs_log helper (generated from .c.in via configure_file)
├── core/
│   ├── Endpoint           Per-endpoint POD + serialise/deserialise
│   ├── ConfigStore        JSON persist in OBS plugin_config dir
│   ├── EndpointRegistry   In-memory list + observer pattern
│   └── ObsServiceImport   Read the running OBS's stream service (pure mapping in ObsServiceMapping)
├── pipeline/
│   ├── EncoderFactory     obs_encoder_create for x264 / NVENC / QSV / AMF
│   ├── OutputController   1× per endpoint, state machine, reconnect backoff
│   └── HealthSampler      2-Hz polling thread, telemetry snapshots
└── ui/
    ├── MultistreamDock    Qt dock with two tabs
    ├── HealthTab          Live grid (QTableView)
    ├── ConfigTab          Endpoint cards
    └── EndpointDialog     Modal settings (incl. Import from OBS + Video canvas)
```

---

## Privacy

StreamMulticast does **not** collect telemetry, contact any servers other than the RTMP endpoints you configure, store data in any cloud, or require an account.

Stream keys are persisted to `%APPDATA%\obs-studio\plugin_config\streammulticast\config.json` in plain text — the same way OBS stores its main stream key. If you are concerned about local-disk exposure, use full-disk encryption (BitLocker on Windows).

---

## License

GPL-2.0-or-later (because libobs is GPL-2.0). See [`LICENSE`](LICENSE).

---

## Author

Built by [Avanatro](https://avanatro.com). Part of the [Avanatro Streamer Tools](https://tools.avanatro.com/) suite:

- [Stream Health Doctor](https://tools.avanatro.com/stream-health/) — free web-based OBS diagnostic HUD
- **StreamMulticast** — this plugin

Contact: contact@avanatro.com — bug reports + feature requests via [GitHub Issues](https://github.com/avanatro/StreamMulticast/issues).
