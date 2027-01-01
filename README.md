# ☆ ovl-sysmodules

[![platform](https://img.shields.io/badge/platform-Switch%201%20%7C%202-898c8c?logo=C++.svg)](https://gbatemp.net/forums/nintendo-switch.283/?prefix_id=44)
[![language](https://img.shields.io/badge/language-C++-ba1632?logo=C++.svg)](https://github.com/topics/cpp)
[![GPLv2 License](https://img.shields.io/badge/license-GPLv2-189c11.svg)](LICENSE)
[![Latest Version](https://img.shields.io/github/v/release/ppkantorski/ovl-sysmodules?label=latest&color=blue)](https://github.com/ppkantorski/ovl-sysmodules/releases/latest)
[![GitHub Downloads](https://img.shields.io/github/downloads/ppkantorski/ovl-sysmodules/total?color=6f42c1)](https://github.com/ppkantorski/ovl-sysmodules/releases)
[![GitHub issues](https://img.shields.io/github/issues/ppkantorski/ovl-sysmodules?color=222222)](https://github.com/ppkantorski/ovl-sysmodules/issues)
[![GitHub stars](https://img.shields.io/github/stars/ppkantorski/ovl-sysmodules)](https://github.com/ppkantorski/ovl-sysmodules/stargazers)

**ovl-sysmodules** is an overlay for starting, stopping and managing sysmodules on the Nintendo Switch and Switch 2, built on [libultrahand](https://github.com/ppkantorski/libultrahand). Open it from any game with [Ultrahand](https://github.com/ppkantorski/Ultrahand-Overlay) to toggle sysmodules on the fly and choose which ones start at boot.

---

## Features

- Start and stop sysmodules at any time, without a reboot
- Turn auto-start on or off for any sysmodule
- Two sections: **Dynamic** (sysmodules that can be toggled live) and **Static** (sysmodules that need a reboot)
- Switch 1 and Switch 2: on Switch 2 it manages [kaiHEN](https://github.com/ouncebrew/kaihen) plugins (see [Switch 2](#switch-2-kaihen))
- Each sysmodule's version, shown next to its toggle
- Switch between sysmodule names and title IDs (Switch 1)
- Hide a sysmodule from the list with a `hide.flag`
- 14 languages, following Ultrahand's language
- Graceful shutdown: sysmodules can ask to be stopped cleanly over IPC instead of being force-closed (see [For Developers](#for-developers))
- Live free system RAM in the header
- Switch 2 style toggles: the switch shows whether a sysmodule is running, and its circle shows whether it auto-starts
- Its own theme and wallpaper (still `.rgba` or animated `.uaw`), separate from Ultrahand's
- Fast and light: the sysmodule list is read once, status checks never hold up a frame, and starting or stopping a sysmodule runs in the background so the overlay never stutters

---

## Installation

1. Install [Ultrahand Overlay](https://github.com/ppkantorski/Ultrahand-Overlay/releases/latest) for your console.
2. Download the zip for your console from the [latest release](https://github.com/ppkantorski/ovl-sysmodules/releases/latest) and extract it to the root of your SD card:
   - **Switch 1:** `ovlSysmodules-nx.zip`
   - **Switch 2:** `ovlSysmodules-ounce.zip`
3. Open Sysmodules from Ultrahand.

> **Note:** Switch 2 requires [kaiHEN](https://github.com/ouncebrew/kaihen) **v1.0.0 or newer**.

On Switch 1, `ovlSysmodules.ovl` alone in `/switch/.overlays/` works too, in English only.

---

## Navigation

| Input | Action |
|---|---|
| `A` | Start or stop the selected sysmodule (Dynamic section) |
| `Y` | Turn auto-start on or off for the selected sysmodule |
| `MINUS` | Show title IDs instead of names (and back). Switch 1 only |
| `B` | Exit |

---

## Dynamic and Static Sysmodules

Both are on one page, Dynamic first. A section with no sysmodules is left out.

### Dynamic

Sysmodules that can be started and stopped at any time. Sysmodules that need a reboot to start but declare a [graceful shutdown](#graceful-shutdown) are listed here too, so they can be stopped from the overlay.

### Static

Sysmodules that need a reboot to work. They can't be started or stopped from the overlay, but their auto-start can still be changed with `Y` (it applies on the next boot).

**Side-note:** Tesla's own sysmodule (`420000000007E51A`) is never listed, so the overlay system can't be stopped by accident.

---

## Hiding a Sysmodule

Put an empty file named `hide.flag` in the sysmodule's `flags` folder and it is no longer listed:

- **Switch 1:** `/atmosphere/contents/<title id>/flags/hide.flag`
- **Switch 2:** `/kaihen/plugins/<name>/flags/hide.flag`

---

## Switch 2 (kaiHEN)

Requires [kaiHEN](https://github.com/ouncebrew/kaihen) **v1.0.0 or newer**.

On Switch 2 the sysmodules are kaiHEN's plugins, each in its own folder (`/kaihen/plugins/<name>/<name>.nso`) and listed by that name.

- They are started and stopped through kaiHEN. A stop asks the plugin to close, waits up to 5 seconds, then ends it.
- Auto-start is on unless the plugin's folder has `flags/manual.flag`, which `Y` makes and removes. A plugin with auto-start off can still be started with `A`.
- Each section is in the order kaiHEN starts the plugins: `load_priority`, then name.
- A `.nso` left directly in `/kaihen/plugins` is moved into its own folder, as kaiHEN does at boot.
- `nx-ovlloader` (which runs the overlays) and `layeredfs` are never listed.

---

## For Developers

### Switch 1

ovl-sysmodules lists every sysmodule in `/atmosphere/contents/` that has a `toolbox.json`.

### `toolbox.json`

```json
{
    "name": "My Sysmodule",
    "tid": "0100000000000F12",
    "requires_reboot": false,
    "version": "1.0.0"
}
```

| Key | Description | Required |
|:---:|---|:---:|
| **name** | Name shown in the list | Yes |
| **tid** | The sysmodule's title ID | Yes |
| **requires_reboot** | `true` if it can only start at boot (Static section) | Yes |
| **version** | Version shown next to the toggle | No |
| **shutdown_service** | Service name for graceful shutdown (up to 8 characters) | No |
| **shutdown_port** | In place of `shutdown_service`, for a sysmodule that serves a named kernel port | No |
| **shutdown_cmd** | IPC command ID for graceful shutdown | No |

### Graceful shutdown

Sysmodules that change system state (like clock or voltage tables) can ask to be stopped cleanly. Add `shutdown_cmd` and either `shutdown_service` or `shutdown_port`:

```json
{
    "name": "My Sysmodule",
    "tid": "0100000000000F12",
    "requires_reboot": true,
    "version": "1.0.0",
    "shutdown_service": "my:srv",
    "shutdown_cmd": 99
}
```

When the sysmodule is stopped, ovl-sysmodules sends that command (no input, no output) to the service or port and waits up to 200 ms for the process to exit. The sysmodule should restore what it changed and exit its main loop.

- **Dynamic** (`requires_reboot: false`): if the graceful shutdown fails or times out, the sysmodule is force-closed.
- **Static** (`requires_reboot: true`): it is **never** force-closed. If the graceful shutdown fails, nothing changes and a notification says so.

### Switch 2

A plugin needs nothing to be listed. An optional `toolbox.json` in its folder, which kaiHEN reads too, can set:

| Key | Description | Default |
|:---:|---|:---:|
| **requires_reboot** | `true` if it can only start at boot (Static section) | `false` |
| **load_priority** | Lower starts first, and is listed first | `50` |

The version is read from the plugin itself: from a version field after the module name in its header (the block at the start of its read-only data, 4-byte aligned: `"NXVR"`, a u32 length, then the text), or else from a `<name> v<version>` string in that data.

---

## File Layout

```
sdmc:/
├── atmosphere/
│   └── contents/
│       └── <title id>/
│           ├── toolbox.json          ← what ovl-sysmodules reads
│           └── flags/
│               ├── boot2.flag        ← auto-start (made / removed with Y)
│               └── hide.flag         ← optional: not listed
├── kaihen/                           ← Switch 2
│   └── plugins/
│       └── <name>/
│           ├── <name>.nso
│           ├── toolbox.json          ← optional
│           └── flags/
│               ├── manual.flag       ← no auto-start (made / removed with Y)
│               └── hide.flag         ← optional: not listed
├── switch/
│   └── .overlays/
│       └── ovlSysmodules.ovl         ← ovl-sysmodules
└── config/
    └── sys-modules/
        ├── lang/                     ← translations
        ├── theme.ini                 ← optional: the overlay's own theme
        ├── wallpaper.rgba            ← optional: the overlay's own still wallpaper
        └── wallpaper.uaw             ← optional: the overlay's own animated wallpaper
```

---

## Building from Source

### Prerequisites

- [devkitPro](https://devkitpro.org) with `devkitA64`, `libnx` and the `switch-portlibs` group
- The Switch 2 devkit, with `libounce` (Switch 2)

### 1. Clone

`libultrahand` is a submodule, so clone with `--recurse-submodules`:

```sh
git clone --recurse-submodules https://github.com/ppkantorski/ovl-sysmodules
cd ovl-sysmodules
```

### 2. Build

```sh
export DEVKITPRO=/opt/devkitpro
make nx         # Switch 1
make ounce      # Switch 2
```

Each lays out the SD card in `out/`. Add `sdout` for the zip: `make nx sdout`, `make ounce sdout`. Build one console at a time.

---

## Contributing

Contributions are welcome. Open an [issue](https://github.com/ppkantorski/ovl-sysmodules/issues/new) or send a [pull request](https://github.com/ppkantorski/ovl-sysmodules/compare).

---

## Credits

- **[WerWolv](https://github.com/WerWolv)**: the original [ovl-sysmodules](https://github.com/WerWolv/ovl-sysmodules)
- **[ppkantorski](https://github.com/ppkantorski)**: ovl-sysmodules on libultrahand
- Everyone who contributed fixes along the way

---

## License

Licensed under the [GPLv2](LICENSE).
