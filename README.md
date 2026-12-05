<h1 align="center">esp32sun</h1>

<p align="center">
  <b>Sun's SPARCstation 1 on the M5Stack Tab5</b> (under way).<br>
  A sun4c workstation from 1989: a 20 MHz SPARC, its MMU, serial ports, clock and NVRAM, on the
  esp32emu family's board runtime. <a href="../sdlsun">sdlsun</a> runs the same machine in an SDL 3
  window.
</p>

## Status

The boot PROM 2.9 probes its devices, prints its banner and runs to its `ok` prompt, at about
17-20% of a real SPARCstation 1's speed on the Tab5 so far. SunOS 4.1.4, installed from its CD
onto a disk image, boots from the SD card to its login. A bwtwo or cgthree framebuffer in SBus slot 3
(their FCode PROMs our own: `tools/fcode`) carries the PROM's and SunOS's console and SunView, with the
Type 4 keyboard and the mouse (checked in [sdlsun](https://github.com/rlucencic/sdlsun) so far,
not yet on the board); without it (the setup's Framebuffer: None) the screen is a terminal
plugged into the serial port ttya, in Sun's console font. SCSI disks, a CD-ROM and the floppy
take images; no network yet. [TODO.md](TODO.md) has the details and what's next.

## Building

ESP-IDF 5.5, the [esp32emu](https://github.com/rlucencic/esp32emu) repository cloned beside this
one; the Tab5 only:

```sh
idf.py -B build-tab5 -DIDF_TARGET=esp32p4 -DSDKCONFIG=build-tab5/sdkconfig build flash
```

## Firmware and software

Neither is included: both are Sun's (now Oracle's) and have never been released for free use.

- **The boot PROM**: a dump of the SPARCstation 1's EPROM (128 KB) as `roms/ss1v29.rom`;
  `idf.py flash` writes it to its partition ([roms/README.md](roms/README.md)).
- **SunOS**: 4.0.3C was the SPARCstation 1's first release (floppies), 4.1.1 to 4.1.4 (Solaris
  1.x) came on CD-ROM; for when SCSI is in.

## Licence

MIT (the code here). The firmware and operating systems it runs have their own owners.
