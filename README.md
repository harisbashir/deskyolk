<p align="center">
  <img src="companion/assets/deskyolk.svg" width="128" alt="DeskYolk logo">
</p>

<h1 align="center">DeskYolk</h1>

<p align="center">
  A touchscreen desk companion for your PC, built on the ESP32 "Cheap Yellow Display".<br>
  <a href="https://harisbashir.github.io/deskyolk/"><b>Web installer</b></a> ·
  <a href="https://github.com/harisbashir/deskyolk/releases/latest"><b>Latest release</b></a> ·
  <a href="docs/protocol.md">Protocol</a> ·
  <a href="docs/adding-a-page.md">Add a page</a>
</p>

<p align="center">
  <img src="docs/images/home.png" width="320" alt="Home page: clock, weather, goal timers and quick actions">
  <img src="docs/images/pc.png" width="320" alt="PC page: CPU and GPU rings with temperature, fan speed, RAM and VRAM">
</p>

DeskYolk turns a cheap ESP32-2432S028 board (2.8", 320×240, touch) into a little screen that sits under your monitor. It shows your PC's load and temperatures, controls your music, launches apps and runs PC actions with one tap, and keeps an eye on your 3D printers.

Plugged into the PC it talks over USB. Unplug it and carry it to another room and it carries on over Wi-Fi, then moves back to USB when you plug it in again. A small Windows tray app (the companion) sends PC stats and media info and runs the button actions.

## What it shows

| | |
|---|---|
| <img src="docs/images/home.png" width="320" alt="Home page"> | **Home**: clock and weather, compact PC stats, the two printers that matter most right now (printing first), three quick PC actions and 10/30-minute goal timers. |
| <img src="docs/images/pc.png" width="320" alt="PC page"> | **PC**: rings for CPU and GPU load, temperature and fan speed, plus RAM and VRAM use. |
| <img src="docs/images/apps.png" width="320" alt="Apps page"> | **Apps**: up to six one-tap launchers for apps on your PC, and six PC actions below them: mic mute, audio output, screenshot, lock, sleep and Wake-on-LAN. |
| <img src="docs/images/music.png" width="320" alt="Music page"> | **Music**: what's playing (Spotify or any Windows media session) with album art, play/pause, next, previous, volume and mute, and a button that opens Spotify (or your default music app). |
| <img src="docs/images/printers.png" width="320" alt="Printers page"> | **Printers**: live status for up to six printers, any mix of Klipper/Moonraker and Bambu Lab, two cards per row. Scroll down for more. Bambu status comes from Bambu's cloud through the PC app and is read-only. |
| <img src="docs/images/klipper.png" width="320" alt="Klipper printer detail view"> | **Klipper controls**: tap a Klipper printer for temperatures, pause, resume and cancel, starting a print from its files, macros and more. |

Pages are modules, so new ones are easy to add (see [Adding a page](docs/adding-a-page.md)).

## What you need

- An **ESP32-2432S028** ("Cheap Yellow Display", CYD). The USB-C variant with the CH340 serial chip is the one tested; boards with ST7789 and ILI9341 panels both work.
- A **USB data cable** (some cables only charge).
- A **Windows 10 or 11 PC** for the companion app. Without it the board still shows the clock, timers and Klipper printers.
- **Chrome or Edge** on a desktop, to flash the board from the browser.
- Optional: up to six printers: Klipper with Moonraker and/or Bambu Lab. OctoPrint support is planned.

## Setup

### 1. Flash the board

Open the **[web installer](https://harisbashir.github.io/deskyolk/)** in Chrome or Edge, plug the CYD in, click **Connect & Install** and pick its serial port (usually "USB-SERIAL CH340"). It takes about a minute. Re-installing later keeps your Wi-Fi and pairing.

If no port shows up, install the [CH340 driver](https://www.wch-ic.com/downloads/CH341SER_EXE.html) and try another cable. To flash a `.bin` file yourself, see [Flashing manually](#flashing-manually).

### 2. Join Wi-Fi

<img src="docs/images/wifi-setup.png" width="320" align="right" alt="Wi-Fi setup screen">

On first boot DeskYolk asks you to tap a few crosses to calibrate the touchscreen, then shows the Wi-Fi setup screen.

On your phone, join the **`DeskYolk-Setup`** network. A setup page opens (if it doesn't, browse to the address on the screen). Pick your home network and enter its password; DeskYolk restarts and connects.

Wi-Fi lets the board reach your printers and keep working away from the PC. Over USB it works with the PC app even without Wi-Fi.

<br clear="right">

### 3. Install the Windows app

Download **`DeskYolk.exe`** from the [latest release](https://github.com/harisbashir/deskyolk/releases/latest) and run it.

- **SmartScreen** may say "Windows protected your PC", because the app isn't code-signed. Choose **More info › Run anyway**.
- It copies itself to `%LOCALAPPDATA%\DeskYolk`, adds a Start menu shortcut, starts with Windows and lives in the tray.
- It asks for **admin rights** each time it starts. Choose **Yes** so it can read CPU temperature and fan speeds; choose **No** and everything else still works. Apps you launch from the board still start without admin rights.
- **CPU temperature and fans** also need the free [PawnIO](https://pawnio.eu) driver. The first time the app runs as admin it offers to install it (or use **Install PawnIO** under Settings › Board › Sensors), then restarts. Without it the board shows "—" for those values.

### 4. Pair

<img src="docs/images/pair.png" width="320" align="right" alt="Pairing code screen">

The app finds the board over USB or on your network, and DeskYolk shows a six-digit code. Type it into the window the tray app opens.

That's it: stats, music and app buttons appear. Tap the icons on the side rail to move between pages.

If the app can't find the board over Wi-Fi (some routers and firewalls block `deskyolk.local`), hold the top of the side rail for three seconds to see the board's details, and enter its address in Settings › Board › Address.

<br clear="right">

## Settings

Double-click the tray icon to open Settings.

| Tab | What's there |
|---|---|
| **Board** | Connection, the board's address, sensors (PawnIO), **Check for Updates**, pairing |
| **Home** | Weather city and units, the three quick actions on the Home page, Wake-on-LAN details |
| **Apps** | The six app buttons (any program or shortcut); their icons are sent to the board |
| **Printers** | Up to six printers in order. Add a Klipper printer by its Moonraker address (for example `http://192.168.1.50:7125`) and optional API key. Add a Bambu printer by signing in to Bambu Lab once and picking it from your account. |
| **Display** | Brightness and dimming when idle |

Your Bambu Lab password is used once to sign in and is never stored. The sign-in token is encrypted for your Windows account. Weather comes from [Open-Meteo](https://open-meteo.com); only the city name is sent.

## Updating

**Settings › Board › Check for Updates** updates both the Windows app and the board's firmware (over USB or Wi-Fi). You can also re-run the web installer at any time; it keeps your settings.

**Coming from Desk Buddy?** This project used to be called Desk Buddy. An installed Desk Buddy app updates itself to DeskYolk, moves its settings across and replaces its Start menu shortcut and startup entry. The board keeps its Wi-Fi and pairing.

## Flashing manually

Every [release](https://github.com/harisbashir/deskyolk/releases/latest) has two firmware files:

| File | Flash at | Use it for |
|---|---|---|
| `deskyolk-full.bin` | `0x0` | A new board, or starting fresh. Complete image (bootloader, partition table, app). **Wipes Wi-Fi, pairing and touch calibration.** |
| `firmware.bin` | `0x10000` | Updating a board that already runs DeskYolk. App only; **keeps its settings**. |

**[ESP Tool (esptool-js)](https://espressif.github.io/esptool-js/)** is Espressif's own browser flasher and the easiest way to write a `.bin`:

1. Open it in Chrome or Edge and plug in the board.
2. Leave the baud rate at 921600 (use 115200 if it fails), click **Connect** and pick the CH340 port.
3. Under **Program**, set **Flash Address** to `0x0` and choose `deskyolk-full.bin` (or `0x10000` and `firmware.bin`).
4. Click **Program**, wait for it to finish, then press the board's **RST** button.

Other good options:

- [Adafruit WebSerial ESPTool](https://adafruit.github.io/Adafruit_WebSerial_ESPTool/): in the browser; can write several files at their offsets in one go.
- [ESPTool by Spacehuhn](https://esptool.spacehuhn.com/): in the browser; very simple.
- [Espressif Flash Download Tool](https://www.espressif.com/en/support/download/other-tools): a Windows desktop app.
- [esptool](https://docs.espressif.com/projects/esptool/en/latest/esp32/) on the command line:

  ```sh
  pip install esptool
  esptool.py --chip esp32 write_flash 0x0 deskyolk-full.bin
  ```

Browser flashers need Web Serial, which means Chrome, Edge or Opera on a desktop; Firefox and Safari don't have it. If the board won't connect, hold **BOOT**, press and release **RST**, then release **BOOT** to force download mode.

## Building from source

### Firmware

Needs [PlatformIO](https://platformio.org/).

```sh
cd firmware
pio test -e native         # host unit tests
pio run -e cyd -t upload   # build and flash over USB
pio run -e cyd_debug       # build with serial debug commands
```

The panel driver is chosen at build time: `-DDB_PANEL_ST7789` (default) or `-DDB_PANEL_ILI9341`. If a board shows wrong colours, press BOOT on the bring-up screen to cycle the invert and BGR settings; the choice is saved.

### Windows app

Needs the [.NET 8 SDK](https://dotnet.microsoft.com/download/dotnet/8.0).

```sh
cd companion
dotnet test
dotnet publish src/DeskYolk.Companion -c Release -r win-x64
```

### Screenshots

The board screenshots in this README come from a desktop simulator that runs the real UI code with made-up data, so no board is needed. It needs `make`, a C/C++ compiler and Python with Pillow, and uses the libraries PlatformIO has already downloaded (run the firmware build and tests once first).

```sh
python3 tools/sim/shoot.py      # writes docs/images/*.png
```

### Testing without Windows

`tools/fake_companion.py` stands in for the Windows app: it pairs with the board and sends test data.

## Releasing

Bump `DB_VERSION` in `firmware/platformio.ini` and `<Version>` in the companion project, then push a matching tag `vX.Y.Z`. The `release` workflow builds `DeskYolk.exe`, `firmware.bin` and `deskyolk-full.bin`, publishes a GitHub Release and deploys the web installer to GitHub Pages (Settings › Pages › Source: GitHub Actions).

## Project layout

| Folder | What |
|---|---|
| `firmware/` | PlatformIO project for the ESP32 (LVGL 9 + LovyanGFX) |
| `companion/` | Windows tray app (.NET 8 WinForms) |
| `web-flasher/` | Browser installer page (ESP Web Tools) |
| `tools/sim/` | Desktop simulator that renders the UI to PNGs |
| `tools/` | Font and icon generation, a fake companion for testing |
| `docs/` | Protocol, how to add a page, design notes |

## Hardware notes

- Board: ESP32-2432S028 ("CYD"), USB-C variant, CH340 serial.
- Panel: ST7789 (confirmed with `invert=0`, `bgr=0`), or ILI9341 with `-DDB_PANEL_ILI9341`.
- Touch: XPT2046 on its own SPI bus, calibrated on first boot and saved.

## Licence

MIT. Fonts and icons keep their own licences (see `tools/fonts/README.md`).
