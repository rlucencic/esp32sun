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

**The console's terminal type: make it `sun`.** Suninstall's answer
(`vt100`) goes into `/etc/ttytab`'s console line, and root's `.login`
(`tset`) then sends the VT100's init, `ESC[1;24r ESC[24;1H`: a scrolling
region of 24 rows on our 34-row terminal, the shell below old text. The
`sun` entry is 80 x 34 with the sequences esp32emu's terminal has
(cursor addressing, erasing, insert/delete line and character, bold,
underline, reverse; its reset `ESC [ s`). As root, once:
`sed '/^console/s/vt100/sun/' /etc/ttytab > /tmp/tt && cp /tmp/tt
/etc/ttytab && kill -HUP 1`, then log in again (done on the Tab5's copy,
2026-12-05: a clean full screen after login; the image kept on the PC
still says vt100). In a session still in the 24 rows, `reset` sends
`ESC [ s` and the whole screen scrolls again.

**On the Tab5** (2026-12-05): the image uploaded through the web page's
API (`curl -T`, 425 MB in 5 min 17 s, 1.3 MB/s) into `sun/`, inserted
as sd0; after Start, `B`, `T n`, a blank line, `T boot disk\n`: "SunOS
Release 4.1.4" 20 s later, multi-user ("starting network daemons") 262
s after Start (18-23% speed, 3.7 MIPS in the kernel's idle loop), root's
login, `df` as on the host; the web page shows the disk's free space
(as df) and "SunOS is running: 7760 KB of 16008 KB free". `sync; halt`
before reflashing: "syncing file systems... done", the writes on the card.

## SunView (2026-12-05)

Mini_install leaves SunView out (only the links in /usr/bin and
`sunview1/fileview`, `sv_acquire`, `sv_release`). The CD's
`EXPORT/EXEC/SUN4_SUNOS_4_1_4/SUNVIEW_USERS` (a tar of 2.6 MB: the tools in
`bin/sunview1`, the fonts, defaults, root menu and icons, libsuntool and
libsunwindow) unpacks into /usr. `tools/sunos414/4-sunview.txt` does it from
SunOS with the CD in sr0, on ttya (no framebuffer needed):

```sh
cp --sparse=always sunos414-sun0424.img sunos414-sunview.img
SUN_SD0=sunos414-sunview.img SUN_CD=$CD SUN_SCRIPT=tools/sunos414/4-sunview.txt \
  SUN_UNTIL=halted $H/build/sun_host $ROM 400000
```

(`mount -r -t hsfs /dev/sr0 /cdrom`, `cd /usr`, `tar xpf
/cdrom/export/exec/sun4_sunos_4_1_4/sunview_users`; /usr then 38456 KB
used of 86879.) It also makes the console's terminal type `sun`. Each step
waits for the prompt `ss1# `: a bare `#` matched the motd's "#2" and the
commands typed ahead went into tset's flush (the tar unpacked into / once).

The image (not in git): `~/Development/sun-dl/2026-12-05/sunview/sunos414-sunview.img`.
With a framebuffer (the setup screen's Framebuffer: bwtwo, the default, or
cgthree for colour) and that image in sd0: `boot disk` (or `setenv boot-device disk` and
`setenv diag-switch? false` once), log in as root, `sunview`: the console
window, a shelltool, the clock, the icons. The mouse's first moves go to
SunOS's speed probe (hardware.md: 9600, 4800, then 1200 baud, then eight
packets thrown away), then the pointer follows; the right button gives the
root menu (Shells, Editors, Tools, ..., Exit SunView), focus follows the
pointer. Checked in sdlsun (2026-12-05): typing in the shelltool, a new
Shell Tool from Shells, typing into it.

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

## The network (2026-12-07)

The LANCE's cable is esp32emu's usernet, a NAT in user mode on the host
(192.0.2.0/24): sun_host's `SUN_NET=1` (or `SUN_NET=2325:23` to forward
the PC's 127.0.0.1:2325 to SunOS's telnet), sdlsun's Network row (on by
default; 2324 to telnet, `SDLSUN_FORWARDS` for others). Not on the Tab5
yet. The install answered "no network", so SunOS needs le0's address once,
as root (the host name stays ss1; 127.0.0.1 keeps localhost):

```sh
echo ss1 > /etc/hostname.le0
sed 's/^127.0.0.1.*/127.0.0.1 localhost/' /etc/hosts > /tmp/h
echo '192.0.2.15 ss1 loghost' >> /tmp/h; cp /tmp/h /etc/hosts
echo nameserver 192.0.2.3 > /etc/resolv.conf
```

then reboot (or `ifconfig le0 192.0.2.15 netmask 255.255.255.0 broadcast
192.0.2.255 up`: in.routed, started at boot without le0, picks the
default route up only after its next look). At boot le0 comes up,
in.routed takes the default route from usernet's RIP (`netstat -rn`:
default 192.0.2.2 UG), and 192.0.2.2 is the PC (its 127.0.0.1). Checked
on sun_host and sdlsun (2026-12-07): `ping -s 192.0.2.2` (4-13 ms),
`nslookup example.com` (server dns.usernet: usernet names its own
addresses, as SunOS's nslookup insists on), `telnet <address> 80` and
`HEAD /` (HTTP/1.1 200 OK), telnet to a server on the PC, and from the
PC into SunOS's telnetd through the forward (root's shell in 0.7 s).
SunOS 4's own `gethostbyname` doesn't use DNS (only /etc/hosts or NIS):
names work in nslookup, not in telnet or ftp; ICMP beyond the gateway
isn't forwarded. The PROM's network boot (RARP, TFTP) gets no answer.
