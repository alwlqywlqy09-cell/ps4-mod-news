# NEXORA GoldHEN PRX load probe

This is a separate GoldHEN plugin target. It verifies that GoldHEN can load a NEXORA PRX inside a title process and displays a short system notification. It does **not** render the SDL application, draw a graphical overlay, capture controller input, or run above every system screen.

## Requirements

- A jailbroken PS4 with GoldHEN 2.3 or newer.
- Plugin loading enabled in the GoldHEN Plugins menu.
- OpenOrbis PS4 Toolchain and LLVM 10 or newer.
- GoldHEN Plugins SDK built with the same OpenOrbis toolchain.

The GoldHEN plugin repository documents per-title loading and an optional `[default]` section. A `[default]` plugin is injected into every title process. Start with one test title ID rather than enabling this probe globally.

## Build

Build the GoldHEN SDK first, then run from the repository root:

```sh
export OO_PS4_TOOLCHAIN=/path/to/OpenOrbis/PS4Toolchain
export GOLDHEN_SDK=/path/to/GoldHEN_Plugins_SDK
make -C "$GOLDHEN_SDK"
make prx
```

The output is `build/prx/nexora_probe.prx`. GitHub Actions builds this PRX as a separate artifact from the application PKG.

## Install and test

Copy `nexora_probe.prx` to `/data/GoldHEN/plugins/` on the PS4. Back up `/data/GoldHEN/plugins.ini`, enable plugin loading in GoldHEN, then add a single game title section:

```ini
[CUSA00000]
/data/GoldHEN/plugins/nexora_probe.prx
```

Replace `CUSA00000` with the tested game's actual title ID. Launch that game. The notification `NEXORA PRX loaded (test only; no overlay UI)` confirms the loader callback ran. Remove the entry if the game behaves unexpectedly.

## Overlay limitation

GoldHEN's plugin SDK and sample repository describe PRX loading and game-process hooks. They do not provide a ready-made API for placing an independent SDL window over all PS4 applications. A real in-game overlay requires a renderer/present hook, controller-input routing, title-specific compatibility work, and testing on the console. This probe deliberately does not claim or attempt that behavior.
