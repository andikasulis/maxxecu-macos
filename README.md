# MaxxECU MTune on a Mac (Wine)

Run **MaxxECU MTune**, the tuning software for MaxxECU engine management, on a Mac with Apple Silicon or Intel under Wine, with no Windows VM. A small USB bridge lets MTune reach the ECU's USB chip from macOS.

🇮🇩 **[Baca dalam Bahasa Indonesia →](README.id.md)**

![MaxxECU MTune 1.162.1 running on a MacBook (Apple M1, macOS 26) under Wine, showing the fuel (VE) table of the BMW S54 base map](docs/mtune-fuel-table.jpg)
*MTune 1.162.1 on an Apple M1 MacBook (macOS 26), opened from the MaxxECU MTune app: the fuel (VE) table of one of MTune's own base maps (BMW S54 NA). Offline: no ECU connected.*

| | Status |
|---|---|
| MTune 1.162 runs (Apple M1, macOS 26) | ✅ Opens, all menus and pages work, offline maps can be edited |
| Installer on a clean Mac, Apple Silicon and Intel | ✅ Tested in CI on every change (macOS 26), MTune download and start included |
| USB bridge: MTune finds and opens the ECU, talks through the bridge | ✅ Tested with a simulated ECU |
| Connected to a real MaxxECU | ⏳ Not tested yet: please report your results |

> **Not affiliated with MaxxECU / Maxxtuning.** This repo contains no MaxxECU, FTDI or Microsoft software. You download MTune from maxxecu.com yourself. Tuning an engine can destroy it. Save a copy of your map before writing anything to the ECU, and only write once you have seen the connection stay stable.

## Quick install

Open **Terminal** (press **⌘ Space**, type `Terminal`, press Return), paste this line and press Return:

```bash
curl -fsSL https://raw.githubusercontent.com/andikasulis/maxxecu-macos/main/install.sh | zsh
```

That's all. The installer:

1. checks your Mac: macOS 11 or newer, about 4 GB free; on Apple Silicon it offers to install Rosetta 2 if it is missing (macOS may ask for your password for that);
2. downloads the current MTune from maxxecu.com, or uses the `MTune-Installer-*.msi` already in your **Downloads** folder;
3. installs Wine and MTune, sets up the USB bridge and adds **MaxxECU MTune** to `~/Applications`.

It takes 5 to 10 minutes, depending on your internet connection. Nothing else is needed: no Homebrew, no Xcode tools. Running it again is safe and updates everything, including a newer MTune.

- **The .msi is somewhere else?** Pass its path: `curl -fsSL …/install.sh | zsh -s -- ~/path/to/MTune-Installer-1.162.1.msi`
- **Already using [link-ecu-macos](https://github.com/andikasulis/link-ecu-macos)?** Its Wine is reused, so nothing big is downloaded.

## Opening MTune

- **Spotlight:** press **⌘ Space**, type `MTune`, then press Return.
- **Launchpad:** click **MaxxECU MTune**.
- **Finder:** press **⌘⇧H**, open **Applications**, double-click **MaxxECU MTune**. Drag it to the Dock for next time.

To connect: power the ECU, plug in the USB cable, then open MTune. MTune finds the ECU by itself; there is no COM port to choose. The first start takes about a minute (the splash screen sits on "updating version display"); later starts are quicker.

## How it works

MTune is a .NET program. It talks to the ECU's USB chip, an FTDI FT230X (`0403:9728`), through FTDI's D2XX library (`ftd2xx64.dll`). FTDI's library needs FTDI's Windows driver, which can't run under Wine. So:

```
MTune ── FTD2XX_NET.dll ── ftd2xx64.dll (this repo) ──TCP 127.0.0.1:9728── ftdi-bridge ── libftdi/libusb ── FT230X ── ECU
           (FTDI, .NET)      (Windows, under Wine)                          (native macOS)
```

- **`bridge/ftd2xx64.dll`** replaces FTDI's DLL in MTune's folder (the original is kept as `ftd2xx64.dll.orig`). It has all 55 `FT_*` functions that FTDI's .NET wrapper looks up and forwards them to the bridge.
- **`bin/ftdi-bridge`** is a native macOS program (universal: Apple Silicon and Intel, macOS 11+) that owns the USB device through libftdi. A reader thread per device buffers incoming bytes the way FTDI's driver does, so MTune's "how many bytes are waiting?" calls are answered at once.
- **`scripts/mtune`** (what the app runs) starts the bridge, puts the bridge DLL back if an MTune update restored FTDI's, runs MTune, and stops the bridge when MTune closes.
- **.NET** comes from wine-mono, which ships with Wine. No Microsoft .NET install is needed.
- **FTDI's Windows driver**, which MTune's own installer tries to install, is skipped: it can't work under Wine (it would stop at a "DPInst.exe does not execute" box), and the bridge takes its place.
- **On Apple Silicon** Wine runs under Rosetta 2 with one small fix in `wow64cpu.dll`; see [wine/README.md](wine/README.md).

Everything the installer creates: `~/.wine-mtune` (Wine prefix with MTune), `~/Applications/MaxxECU MTune.app`, `~/Library/Application Support/maxxecu-macos` (this repo, when installed with curl), `~/Library/Caches/maxxecu-macos`, and `~/Applications/Wine MTune.app` unless link-ecu-macos's Wine was reused.

### Calls MTune makes

Traced with a simulated ECU (`FTD2XX_TRACE`): list devices, open by serial number, read the device info, 921600 baud 8N1, no flow control, 4 ms latency timer, 300 ms timeouts, then write and read. MTune never programs the FT230X's EEPROM; the DLL refuses EEPROM writes anyway.

## Troubleshooting

- **MTune says DISCONNECTED with the ECU plugged in.** Check the bridge log, `~/Library/Logs/maxxecu-macos/bridge.log`: it should say `1 FTDI device(s) present`. If it says 0, try another cable or port. Then quit MTune, open it again and look again.
- **See every USB call.** Quit MTune, then run it from Terminal:
  ```bash
  FTD2XX_TRACE='Z:\tmp\ftd2xx-trace.txt' FTDI_BRIDGE_LOG=1 ~/Library/Application\ Support/maxxecu-macos/scripts/mtune
  ```
  The DLL's calls go to `/tmp/ftd2xx-trace.txt`; the bridge's to `~/Library/Logs/maxxecu-macos/bridge.log`. Please attach both when you open an issue.
- **MTune sometimes takes a minute or two to open.** Under Wine, about every other start of MTune stops for good on its splash screen ("MTune is updating version display…"). It happens with FTDI's own DLL too, so it isn't the USB bridge, and no network or settings change avoids it. MTune's log always stops right after `UpdateShortcutsTreeView`; on a good start the main window (`page show time`) follows one second later. Most likely a message between MTune's splash-screen thread and its main window gets lost in Wine. The launcher watches for this and starts MTune again by itself, up to 5 times, which costs about 35 seconds each time. Each restart is noted in `~/Library/Logs/maxxecu-macos/bridge.log`; MTune's own output is in `mtune.log` next to it.
- **Wi-Fi scan messages in the log** (`WlanRegisterNotification … not implemented`) are harmless: Wine has no Wi-Fi API. Connecting over the MaxxECU Wi-Fi module is not supported.

## Building

```bash
make -C bridge                  # bridge/ftdi-bridge (needs libftdi, libusb) and ftd2xx64.dll (needs mingw-w64)
bridge/build-universal.sh       # bin/ftdi-bridge and bin/exe-icon, universal and self-contained (needs cmake)
make -C bridge test/ft-test.exe
python3 -I bridge/test/fake-bridge.py &   # a simulated MaxxECU that echoes what it is sent
WINEPREFIX=~/.wine-mtune wine bridge/test/ft-test.exe   # run from bridge/, next to ftd2xx64.dll
```

The installer uses prebuilt files so users need no compiler: `bridge/ftd2xx64.dll`, `bin/ftdi-bridge`, `bin/exe-icon` and `wine/wow64cpu-rosetta.dll`. CI rebuilds each of them and checks them, and on Apple Silicon and Intel runs the whole installer as a user would, MTune download included, then starts MTune with the bridge.

## Uninstall

```bash
curl -fsSL https://raw.githubusercontent.com/andikasulis/maxxecu-macos/main/install.sh | zsh -s -- --uninstall
```

It lists what it will remove and asks first. Wine is removed only if this installer put it there (link-ecu-macos's Wine stays). Files you saved in your Mac's own folders stay.

## Credits

- `ftdi-bridge` and the DLL's transport are based on the FTDI bridge in [hardparking/link-ecu-linux-tuning](https://github.com/hardparking/link-ecu-linux-tuning) (MIT), which also provides the Rosetta patch for Wine.
- Wine builds by [Gcenx](https://github.com/Gcenx/macOS_Wine_builds); .NET by [wine-mono](https://gitlab.winehq.org/mono/wine-mono).

MIT License, see [LICENSE](LICENSE).
