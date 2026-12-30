# Hatari bare metal for Raspberry Pi 2, 3 and 4 (no OS)

An **unofficial** experimental bare metal port of the Atari ST emulator
[Hatari](https://www.hatari-emu.org/) (v2.6.1): the Raspberry Pi boots straight into the
emulator (without OS). The hardware is driven by [Circle](https://github.com/rsta2/circle) and
[circle-stdlib](https://github.com/smuehlst/circle-stdlib). This project is not affiliated with
the Hatari team: please do not report problems with this port to them.

One SD card for the Raspberry Pi 2, 3 and 4 (32-bit; `config.txt` picks the right kernel).
**Only tested on a Raspberry Pi 3 Model B (2016)**: the Pi 2 and Pi 4 versions are built but
untested. On the Pi 2 (Cortex-A7 at 900 MHz), the 68000 runs without cycle exact emulation by
default, to keep up with real time; it can be turned back on in the "CPU" dialog (F12), and the
choice is saved in `hatari.cfg` (a `hatari.cfg` saved on another model keeps its own setting).
The Pi 5 is not supported (Circle supports it in 64-bit mode only).

![](./hatari_pi3.jpg)

## What works

- ST, Mega ST and STE at 8 MHz, cycle exact (not cycle exact by default on the Pi 2; no TT or
  Falcon)
- Mega STE, at 8 or 16 MHz with cache when the program asks for it (no FPU). On the Pi 3,
  programs measured so far keep up at 16 MHz (55 to 73 % of the time budget), but the GEM desktop
  at 16 MHz does not (115 %): sound and picture then stutter. On the Pi 2 (not measured), it is
  likely too slow at 16 MHz: choose it only if it keeps up, possibly without cycle exact and
  prefetch (CPU dialog)
- The Pi has no clock: the Mega ST and Mega STE clock does not give the real date
- 1080p output at 60 Hz (or 50 Hz)
- status panel moved on the right
- sound on the headphone jack or on HDMI
- USB keyboard and mouse
- Hatari's own user interface (F12)
- `.ST` and `.MSA` floppy images on a USB stick, read and write
- GEMDOS hard disk : because of sector caching HD needs to be on a separate dedicated partition or media (2nd USB stick for instance)
- sound (WAV) and screen captures

Not supported for the moment : USB joysticks, MIDI, real-time clock (new files do not get a correct date).

## Building

Have a look at yml build script [here](.github/workflows/build.yml) to see what you need on your Linux

`tools/setup.sh 2`, `3` (default) or `4` prepares a clone for one model; build each model in
its own clone, then gather the kernels (`kernel7.img`, `kernel8-32.img`, `kernel7l.img`) in
`projects/hatari-pi/` before running `tools/sdcard.sh`, which uses those that are present.

The path of the repository must not contain spaces.

[EmuTOS](https://emutos.sourceforge.io/) is a free TOS replacement, to be downloaded separately
(256 KB version). The US version runs at 60 Hz, the European ones (`etos256uk.img`,
`etos256fr.img`...) at 50 Hz. `KEYMAP` selects the keyboard layout used for
text fields in the user interface (for example `KEYMAP=FR tools/sdcard.sh ...`; default: `US`).

Finally, copy the contents of `sdcard/` to the root of an SD card, formatted as FAT32 with an MBR
partition table.

## Display

The ST image is drawn in a 960x540 framebuffer (TV or RGB style selectable), which the firmware scales to the HDMI mode set
in `config.txt`. The default mode, 1920x1080 at 60 Hz (`hdmi_mode=16`), gives an exact x2 scaling;
`hdmi_mode=31` selects 1920x1080 at 50 Hz, the PAL rate, if the display accepts it.

The emulation runs at the ST's own rate (50.05 Hz in PAL, 60 Hz in NTSC, 71 Hz in monochrome),
independently of the display. The **VSync** box at the bottom of the "Hatari screen options" dialog
(F12, then "Hatari screen") chooses how frames are shown; it is saved in `hatari.cfg`:

- **unchecked** (default): a single framebuffer, drawn while it is displayed. No added latency,
  but a tear line can be seen. It is most visible when the ST and the display have almost the
  same rate (50.05 Hz on a 50 Hz display: the line slowly moves up the screen); at 60 Hz it moves
  at every frame and is hardly visible, but 50 Hz programs scroll unevenly.
- **checked**: three framebuffers. Each ST frame is drawn in a hidden one, then shown at the next
  refresh of the display. No tearing; 0 to one refresh period of added latency. When the rates
  differ, frames are shown twice or dropped (on a 50 Hz display, one PAL frame is dropped about
  every 19 s).

If the firmware cannot allocate three framebuffers (about 6.2 MB of GPU memory), the box has no
effect. With `gpu_mem=16` (fast boot), remove that line from
`config.txt` if this happens.

## Sound

The output is chosen in the "Sound" dialog (F12), under "Output":

- **Headphones** (default): headphone jack, any playback frequency. Choosing it selects
  50066 Hz, the STE's own DMA rate, which can then be changed.
- **HDMI**: HDMI only, always at 48000 Hz (HDMI accepts standard rates only). The provided
  `config.txt` sets `hdmi_drive=2` (HDMI mode with sound, even if the display does not announce
  it). If the firmware still sends no sound, the headphone jack is used instead (see the log).
  A TV may add its own delay to the sound.

## Default settings

STE, TV monitor, sound at 50066 Hz (the STE's own DMA rate), UK EmuTOS (`etos256uk.img`). Settings saved from the F12 menu go
to `data/hatari/hatari.cfg` on the SD card and are loaded at the next start.

## USB sticks

FAT32, with an MBR partition table.

- **Floppy images**: `/usb` in Hatari. Changes stay in memory until you press F12 or eject the
  disk: **switching off before that loses them**. The previous image is kept as `.bak`.
- **Hard disk**: `/hd`, the stick with an `HDISK` folder at its root. Its `C`, `D`... subfolders
  become the drives. Data is written 20 seconds after the last change: a `*` next to the HD light
  means that some data has not been written yet.

The hard disk keeps data in memory before writing it, so nothing else may write to its USB stick
while it is in use:

- a hard disk on the SD card, or on the stick of an inserted floppy disk, is disabled (with a
  message);
- a floppy image, a sound capture or a screenshot on the stick of an active hard disk is refused.

With two sticks (floppies and captures on one, `HDISK` on the other) everything works at once.
With a single stick holding `HDISK`, use either the hard disk or floppies and captures: turn the
hard disk off in the "Hard disks" dialog to use floppies from that stick.

Write protection is on by default. It can be changed in the "Floppy disks" and "Hard disks" dialogs.

## Layout

| Folder | Contents |
|---|---|
| `projects/hatari-pi` | Raspberry Pi code; `compat/` stands in for SDL |
| `projects/common` | profiler, inter-core queue |
| `patches/hatari` | changes to Hatari v2.6.1, applied in order |
| `patches/circle` | fixes for Circle |

Hatari and circle-stdlib are Git submodules pointing to their official repositories.
`tools/setup.sh` applies the patches to them.

Core 0 handles USB, files and sound output; core 1 runs the emulation; core 2 converts the
picture; core 3 generates the sound.

## Licence

GNU GPL version 3, see `COPYING`. Hatari is licensed under the GPL version 2 or later, Circle
under the GPL version 3. The Raspberry Pi firmware has its own licence (`LICENCE.broadcom`).

## Release notes

### Changes since v2.6.1.0

Models:

- One SD card for the Raspberry Pi 2, 3 and 4: `config.txt` picks `hatari-pi2.img`,
  `hatari-pi3.img` or `hatari-pi4.img` (the Pi 4 also gets its firmware and `armstub7-rpi4.bin`).
  Only the Pi 3 has been tested.
- Pi 2: the 68000 is not cycle exact by default (can be turned back on in the "CPU" dialog).

Machines:

- Mega ST and Mega STE are available again in the "System" dialog (machine list as in Hatari;
  TT and Falcon stay unavailable). The Mega STE runs at 16 MHz with cache when the program asks
  for it; the GEM desktop does not keep up at 16 MHz on the Pi 3.
- The status panel shows the CPU frequency and mode again (for example "8MHz(CE)").

Sound:

- New "Output" choice in the "Sound" dialog: headphone jack or HDMI (48000 Hz). `config.txt`
  sets `hdmi_drive=2`; if HDMI sound cannot start, the headphone jack is used instead.
- The "Sound" dialog fits on screen again (25 rows).

USB sticks:

- New rule between the hard disk and the other files (see "USB sticks"): a hard disk on the SD
  card or on the stick of an inserted floppy is disabled, and a floppy, sound capture or
  screenshot on the stick of an active hard disk is refused, with a message.
- The hard disk on its own second stick is read and write, as before. New: with a single stick
  holding `HDISK` (shared with the floppies), the hard disk can now be written too (it was
  read-only in that case); the floppies and captures of that stick are then refused while the
  hard disk is on.

Other:

- Development features (serial commands, profiler, benchmark mode, periodic measurements in the
  log) are no longer built; the serial log only reports start-up and events.
