# TPFanCtrl2

Fan control for ThinkPads running Windows 10/11.

This repository carries on FanDjango's TPFanCtrl2 line, which was archived
in August 2026. The full history is preserved here: every branch and tag,
and the release binaries from V2.3.4 through V2.3.23 mirrored under
[Releases](../../releases).

## Lineage

troubadix's TPFanControl (thinkwiki.de) → [ThinkPad-Forum/TPFanControl](https://github.com/ThinkPad-Forum/TPFanControl)
→ [byrnes' dual-fan mod](https://github.com/byrnes/TPFanControl)
→ [Shuzhengz/TPFanCtrl2](https://github.com/Shuzhengz/TPFanCtrl2)
→ [FanDjango/TPFanCtrl2](https://github.com/FanDjango/TPFanCtrl2) (archived)
→ this repository. Public domain all the way through.

## How it works

One executable, two roles:

- The **engine** owns the embedded controller and drives the fan from a
  configurable temperature curve. It runs either as a plain window or as
  the `TPFanControl` Windows service, which controls the fan from boot as
  SYSTEM with no window.
- The **tray window** is a client of the engine. With the service running
  it needs no rights at all: it draws the state the engine publishes,
  mirrors the engine's log and hands over mode changes.

## Changes since FanDjango V2.3.23

- Fixed a crash that killed a tray client on its first data cycle
  (uninitialized sensor name pointers in the client path).
- The engine log is mirrored into client windows, timestamps intact,
  including a backlog of recent lines when the window starts.
- The tray menu no longer competes with the engine for the EC mutex;
  the hardware toggles are grayed out in a client.
- `ErraticSensorGuard` quarantines sensors that swing tens of degrees
  back and forth between cycles: multiplexed EC registers on newer
  machines that hold no temperature.
- `LidSmartLevel` runs a second smart profile while the lid is closed,
  for machines that work docked. It needs `PowerSuspendMode=2`, smart
  mode and `Level2=` lines in the ini.
- The EC is reached through [PawnIO](https://pawnio.eu), so fan control
  works with memory integrity (HVCI) enabled. TVicPort remains as a
  fallback in the x86 build, loaded dynamically only when needed.
- **Start with Windows** manages a Startup folder shortcut instead of a
  run key entry, which Windows 11 was seen silently skipping at logon.

## Requirements

The EC is reached through one of two port drivers, tried in this order
(override with `PortBackend=` in the ini):

- **PawnIO**: install it from [pawnio.eu](https://pawnio.eu) or
  `winget install namazso.PawnIO`, and keep `LpcACPIEC.bin` and
  `LpcThinkpadEC.bin` (bundled here under `fancontrol/pawnio/`, separate
  files on each release) next to the exe. The driver is WHQL-signed and
  works with memory integrity (HVCI) enabled; this is the right choice
  on any current Windows 11 machine, where TVicPort's driver is refused.
  `LpcThinkpadEC.bin` reaches the EC through the ThinkPad window at
  0x1600, `UseTWR` included, and only loads on ThinkPads;
  `LpcACPIEC.bin` covers the classic ports 0x62/0x66. The program uses
  whichever of the two load and tries 0x1600 first.
- **TVicPort**: put `TVicPort.dll` next to the exe with its kernel
  driver (`TVicPort64.sys` in `System32\drivers`) in place. Both ship
  with the original TPFanControl installer from the SourceForge days;
  uninstalling that program removes them again, so keep your own
  copies. Only works with memory integrity off. `TVicPort.dll` is
  32-bit, so it needs the x86 build.

## Install

1. Install the PawnIO driver from [pawnio.eu](https://pawnio.eu) or with
   `winget install namazso.PawnIO`. Without it, or TVicPort in its place,
   the program tries for three minutes and then stops with "No port
   backend could be opened".
2. Put `TPFanControl.exe`, `TPFanControl.ini`, `LpcACPIEC.bin` and
   `LpcThinkpadEC.bin` (or `TVicPort.dll`) in a folder of their own, e.g.
   `C:\Program Files\TPFanCtrl2`. Releases ship the x64 build as
   `TPFanControl.exe` and the x86 build as `TPFanControl-x86.exe`; take
   the x64 one unless you run 32-bit Windows or need TVicPort. The exe
   works under either name.
3. Run the exe as administrator once and enable **Start with Windows** in
   the tray menu. That installs and starts the service and puts a
   shortcut in your Startup folder that brings up the tray window at
   logon, without elevation prompts. `TPFanControl.exe -i` as
   administrator only installs and starts the service, no shortcut. Up
   to 2.5.0 the toggle wrote a run key entry instead, which Windows 11
   was seen silently skipping at logon. Flipping the toggle in either
   direction also cleans up such a leftover entry.
4. Adjust `TPFanControl.ini` next to the exe. The ones that matter most:
   - `Level=temp fan hystUp hystDown`: the fan curve, one line per step
   - `IgnoreSensors=`: sensors that should not drive the fan
   - `SingleFan=1`: on machines with one fan
   - `PowerSuspendMode=2`: keep controlling the fan with the lid closed,
     for docked use; the default hands the fan to the BIOS on lid close

To uninstall, disable **Start with Windows** in the menu and delete the
folder. `TPFanControl.exe -u` as administrator only removes the service
and leaves `TPFanControl.lnk` in your Startup folder, so delete that too.

## Building

Visual Studio Build Tools with the C++ workload, toolset v145. From a
developer prompt:

```
msbuild fancontrol\fancontrol.sln /p:Configuration=Release /p:Platform=x64
msbuild fancontrol\fancontrol.sln /p:Configuration=Release /p:Platform=Win32
```

The x64 build ends up in `fancontrol\x64\Release`, the x86 build in
`fancontrol\Release`.

The icon helper projects under `TPFCIcon` and `TPFCIcon_noballons` still
name the v143 toolset; add `/p:PlatformToolset=v145` when building them
with current tools.

## Tested hardware

ThinkPad X13 Gen 3 (21BN, single fan) runs the service + tray setup as
its daily driver. For models confirmed on earlier versions, see the
[upstream README](https://github.com/Shuzhengz/TPFanCtrl2#readme).

## License

Public domain (Unlicense), inherited from upstream. `LpcACPIEC.bin` and
`LpcThinkpadEC.bin` are PawnIO modules and stay LGPL-2.1, see
`fancontrol/pawnio/COPYING`.
No warranty: this program writes to your embedded controller, use it at
your own risk.
