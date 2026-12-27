# Fujitsu ARROWS Tab Q737 (`FARV04001Z` / `FJNB2C3`) — macOS Kexts & Tablet App

Custom macOS kernel extensions and native tablet UI utility built for the **Fujitsu ARROWS Tab Q737** (Intel Core m3-7Y30, HD Graphics 615, Sunrise Point-LP ISH `8086:9d35`, Fujitsu ACPI `FUJ0421`/`FUJ02E3`, Sierra Wireless `EM7430` WWAN).

Compatible with **macOS Monterey 12.x** and **macOS Ventura 13.x** (`x86_64`).

## Included Components

### 1. `IntelISH.kext` (v1.4.0) — Intel Integrated Sensor Hub & Auto-Rotate
- Native macOS PCI driver for **Intel Sunrise Point-LP ISH (`8086:9d35`)**.
- Implements the full ISH IPC wakeup (`IPC_REG_ISH_RMP2` + doorbell), `MNG_RESET_NOTIFY` handshake, lossless outbound TX FIFO queue, HBM v1.0 client enumeration/flow control, and ISHTP-HID (`{33AECD58-B679-4E54-9BD9-A04D34F0C226}`) sensor descriptor parsing.
- Streams live 32-bit `HID-SENSOR-200073` (`Accelerometer 3D`) X/Y/Z readings and computes `SuggestedRotation` (`0`/`90`/`180`/`270`) in IORegistry (`ioreg -r -c IntelISH -l`).

### 2. `FujitsuSMC.kext` (v1.2.0) — Physical Fujitsu Tablet Button (`FUJ0421` / `FUJ02E3`)
- Native IOKit driver for ACPI `FUJ0421` (`_SB.PCI0.LPCB.BTNS` @ I/O `0xFD70`, `IRQ 5`, `IndexField` regs `0xDE`/`0xDF`) and `FUJ02E3`.
- Emits HID `F18` (`keyCode 79`) on rising-edge button press so `FujitsuTabBar` can toggle the Virtual Keyboard, Rotate screen, or toggle the Software Button Bar.

### 3. `EM7430_WWAN.kext` (v1.1) — Sierra Wireless EM7430 4G LTE
- Codeless `AppleUSBHostMergeProperties` kext for `1199:9077` (Interface 3 → `/dev/cu.wwan` with `Generic GPRS.ccl`).

### 4. `FujitsuTabBar.app` — Resizable Virtual Keyboard & Floating Software Button Bar
- Native Cocoa/AppKit floating non-activating **Virtual Keyboard** (adaptive Light/Dark Mode & Accent Color, S/M/L/100% width presets persisted in `NSUserDefaults`, sticky modifiers, `fn` F1–F12 layer).
- **Floating Software Button Bar** with resizable button sizes (S/M/L/XL), horizontal scroll arrows (`‹ ›`), native macOS Volume & Brightness HUD media keys, Screen Rotation (`0°/90°/180°/270°`), Mission Control, Spotlight, Screenshot, and Lock Screen.
- **Auto-Rotate (Zero-Fork Anti-Beachball)** driven by `IntelISH.kext` via native `fujitsu_daemon` (direct IOKit reads, zero Python/ioreg subprocesses per tick, supports optional `~/.fujitsutabbar_rot` calibration: `invert`, `flip`).
- **Wacom Pen Side Buttons (`056a:51ae`)** via `IOHIDManager` in `fujitsu_daemon` (Barrel Switch 1 & 2 remappable from the menu bar to Right Click, Undo `⌘Z`, or Toggle Keyboard).
- **Auto-Swap Mac OSK** (`AssistiveControl`) on Lock Screen / Unlock.
- Physical Fujitsu button (`F18`) listener + LaunchAgent auto-start.

## Quick Install

### Kexts (OpenCore)
1. Copy `Prebuilt/FujitsuSMC.kext`, `Prebuilt/IntelISH.kext`, and `Prebuilt/EM7430_WWAN.kext` into `EFI/OC/Kexts/`.
2. Register all three in `EFI/OC/config.plist` under `Kernel -> Add` (note: `EM7430_WWAN.kext` is codeless, so leave `ExecutablePath` empty).
3. On **macOS Monterey 12.x**, make sure you use the Monterey build of `AirportItlwm.kext` for Intel Wi-Fi 8265.

### `FujitsuTabBar.app`
```zsh
zsh FujitsuTabBar/install_tabbar_autostart.sh
```
Grant **Accessibility** permission to `/Applications/FujitsuTabBar.app` in **System Settings → Privacy & Security → Accessibility**.

## Building from Source

Requires Xcode Command Line Tools (`clang++`, macOS SDK):

```zsh
# Build FujitsuSMC.kext (macOS 12.0+)
cd Kexts/FujitsuSMC && make clean && make

# Build IntelISH.kext (macOS 12.0+)
cd Kexts/IntelISH && make clean && make
```
