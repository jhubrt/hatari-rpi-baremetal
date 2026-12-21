# Hatari bare metal for Raspberry Pi 3 (no OS)

An **unofficial** experimental bare metal port of the Atari ST emulator
[Hatari](https://www.hatari-emu.org/) (v2.6.1): the Raspberry Pi 3 boots straight into the
emulator (without OS). The hardware is driven by [Circle](https://github.com/rsta2/circle) and
[circle-stdlib](https://github.com/smuehlst/circle-stdlib). This project is not affiliated with
the Hatari team: please do not report problems with this port to them.

Only tested on a Raspberry Pi 3 Model B (2016).

![](./hatari_pi3.jpg)

## What works

- ST and STE at 8 MHz, cycle exact (no Mega STE, TT or Falcon)
- 1080p output at 60 Hz (or 50 Hz)
- status panel moved on the right
- sound on the headphone jack
- USB keyboard and mouse
- Hatari's own user interface (F12)
- `.ST` and `.MSA` floppy images on a USB stick, read and write
- GEMDOS hard disk : because of sector caching HD needs to be on a separate dedicated partition or media (2nd USB stick for instance)
- sound (WAV) and screen captures

Not supported for the moment : USB joysticks, MIDI, HDMI sound, real-time clock (new files do not get a correct date).

## Building

Have a look at yml build script [here](.github/workflows/build.yml) to see what you need on your Linux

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
