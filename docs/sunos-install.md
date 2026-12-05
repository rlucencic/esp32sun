# Installing SunOS 4.1.4 (2026-12-05)

SunOS 4.1.4 (Solaris 1.1.2) installed from its CD image onto a blank
SUN0424 disk, on the host runner (`components/sun4c/host`), 16 MB, the
PROM 2.9: the steps that work, as `SUN_SCRIPT` files in
`tools/sunos414/` (each line waits for text on ttya, then types).

The media (not in git): archive.org's `sunos_202004`,
`Solaris_1.1.2.img.bz2`, unpacked (MD5 `ede0690b3cb3d2abb6bddd8136912106`,
the item's README). Its Sun label: partition a the ISO 9660 filesystem
with the install files, b-f miniroots (c for sun4c: `boot cdrom` takes
`sd@6,0:c`).

## The disk

format.dat (1.32 93/07/26, on the CD) knows the SCSI disks by Sun's names;
`format` 4.1.4 doesn't match INQUIRY: an unlabeled disk asks "Specify disk
type". The miniroot (33280 blocks) is copied into the swap partition b,
which SUN0104's table makes 28140 blocks: too small. SUN0424 (STANDARD:
a 16 MB, b 32 MB, g 356 MB) is the smallest that takes it. A blank
SUN0424 is 425041920 zero bytes (`truncate -s 425041920 sd0.img`; the
boards' drives make it as `BLANK0001.IMG`).

## The steps

```sh
H=components/sun4c/host; ROM=~/Development/sun-dl/2026-12-04/rom/SS1V29.ROM
CD=~/Development/sun-dl/2026-12-05/sunos414/Solaris_1.1.2.img
truncate -s 425041920 sd0.img
# 1: format, label, the miniroot into sd0b, its reboot (~100 s of the SS1's time)
SUN_SD0=sd0.img SUN_CD=$CD SUN_SCRIPT=tools/sunos414/1-format-miniroot.txt SUN_SCREEN=1 \
  $H/build/sun_host $ROM 110000
# 2: the miniroot from sd0b, suninstall's Quick install, Mini_install (~10 min)
SUN_SD0=sd0.img SUN_CD=$CD SUN_SCRIPT=tools/sunos414/2-suninstall.txt SUN_SCREEN=1 \
  $H/build/sun_host $ROM 1500000
# 3: the first boot's questions (hostname ss1, GMT, no network, no root
# password, no user), root's login, halt
SUN_SD0=sd0.img SUN_SCRIPT=tools/sunos414/3-first-boot.txt SUN_SCREEN=1 \
  SUN_UNTIL='Program terminated' $H/build/sun_host $ROM 400000
# then: boot disk to the login prompt
SUN_SD0=sd0.img SUN_SCRIPT=tools/sunos414/boot.txt SUN_UNTIL='login:' $H/build/sun_host $ROM 300000
```

What each asks, in order:

1. The PROM boots from the network after its banner (a new NVRAM sets
   diag-switch?): a break, `n`, a blank line (the first line after `n`
   is lost), `boot cdrom`. MUNIX from the CD: "1 - install SunOS
   mini-root"; "format and/or label disk sd0?" 1, run format: `disk` 0,
   type 7 (SUN0424: "[disk formatted, no defect list found]"),
   `partition`, `select` 1 (SUN0424_STANDARD), `label`, `y`, `quit`,
   `quit`; the miniroot is copied ("Mini-root installation complete");
   1 reboots with `/sbus@1,f8000000/esp@0,800000/sd@3,0:b -sw` (PROM
   2.9 refuses the old `sd(0,3,1)` syntax).
2. At the miniroot's `#`: `suninstall`; 1 Quick installation; terminal 4
   Others, `vt100`; don't preserve partitions; Mini_install (three
   spaces, `x`; Full_install wants more of the host's time); start. It
   relabels the disk its own way (a, b, g /usr, h /home), makes the
   filesystems, extracts root, usr, Kvm, Install, Networking, installs
   the boot block: "System installation completed", "Reboot now?".
3. From the PROM, `boot disk`: GENERIC configures (audio0, esp0, sd0,
   sr0, le0, fd0), checks the filesystems, then "INSTALLATION MESSAGES":
   2 (manual), hostname, time zone (Greenwich Mean Time, GMT), the time,
   no network, confirm (`y` and Return), root's password (Return: none),
   no user account; "Configuration successfully completed", `ss1
   login:`.

The image kept: `~/Development/sun-dl/2026-12-05/install/sunos414-sun0424.img`
(425 MB, not in git), shut down cleanly (`halt`). It boots to `ss1 login:`
in ~58 s of the SS1's time after `boot disk` (host runner and sdlsun
headless, 2026-12-05). Root has no password.

## On a board or in sdlsun

Put the image in the drives' folder (`sun/` on the SD card or in
`~/sdlemu`), into sd0 (SCSI 3); at the PROM: `boot disk`, or once
`setenv boot-device disk` and `setenv diag-switch? false` (then it boots
the disk by itself).

## Notes

- The clock: a new NVRAM makes the PROM restart the clock at 1968-01-01
  ("Starting real time clock"); SunOS then says "TOD clock not
  initialized" and runs in 1970. The PROM also restarts it when the
  seconds don't change within ~430 ms of its start (the host runner's
  clock counts the machine's seconds: there it usually doesn't; on the
  board the host's clock moves). Set the date as root (`date`) if it
  matters.
- SunOS 4.0.3c's floppies don't boot with PROM 2.9 (their boot program
  wants the PROM's old boot table: the handbook gives 4.1.1 or later for
  PROMs 2.4 and up); the PROM reads them correctly.
