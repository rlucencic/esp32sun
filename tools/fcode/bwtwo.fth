\ The bwtwo card's FCode PROM: our own (esp32sun, MIT licence), not Sun's.
\
\ A monochrome SBus framebuffer of 1152 x 900 as the boot PROM, SunOS and
\ NetBSD know Sun's bwtwo: its registers at 0x400000 (NetBSD's struct
\ fbcontrol: the control byte at +0x10, FBC_VENAB 0x40, FBC_TIMING 0x20),
\ its memory at 0x800000, one bit a pixel, 144 bytes a line. Written from
\ Sun's SBus Specification B.0 (appendix C: the FCodes) and "Writing FCode
\ 2.0 Programs" (801-5123, chapter 7, display devices: the properties, the
\ install, remove and selftest routines, fb1-install). OpenBoot 1 FCodes
\ only (fcode-version1: "Style 1", for PROMs 1.x and 2.x), mappings by
\ map-sbus and free-virtual, given back in the reverse order.
\
\   tools/fcode.py tools/fcode/bwtwo.fth -c components/sun4c/fcode_bwtwo.h fcode_bwtwo

hex
fcode-version1

" bwtwo" name
" display" device-type
" esp32sun,bwtwo" model

d# 1152 constant fb-width
d#  900 constant fb-height
d#  144 constant fb-linebytes
h# 40.0000 constant ctl-offset   h#     20 constant /ctl
h# 80.0000 constant fb-offset    h# 2.0000 constant /fb        \ 900 lines of 144 bytes in 128 KB

\ reg: the card from its base (NetBSD's and OpenBSD's drivers add the
\ register and memory offsets to the first entry's)
my-address my-space xdrphys  fb-offset /fb +  xdrint xdr+  " reg" attribute
\ the vertical retrace's interrupt: SBus level 5 (the CPU's level 7, video)
5 0 intr
5 xdrint " interrupts" attribute

fb-width     xdrint " width" attribute
fb-height    xdrint " height" attribute
1            xdrint " depth" attribute
fb-linebytes xdrint " linebytes" attribute

-1 value ctl-adr
-1 value fb-adr

: map-in  ( offset size -- virt )  swap my-address +  swap map-sbus  ;
: ctl!  ( byte reg -- )  ctl-adr + c!  ;
: video-on   ( -- )  h# 60 h# 10 ctl!  ;      \ video and timing
: video-off  ( -- )  h# 20 h# 10 ctl!  ;      \ timing only

: bw2-install  ( -- )
   ctl-offset /ctl map-in is ctl-adr
   fb-offset /fb map-in is fb-adr
   fb-adr is frame-buffer-adr
   default-font set-font
   frame-buffer-adr xdrint " address" attribute
   fb-width fb-height  over char-width /  over char-height /  fb1-install
   video-on
;

: bw2-remove  ( -- )
   video-off
   fb-adr /fb free-virtual    -1 is fb-adr  -1 is frame-buffer-adr
   ctl-adr /ctl free-virtual  -1 is ctl-adr
;

: bw2-selftest  ( -- failed? )  false  ;

['] bw2-install  is-install
['] bw2-remove   is-remove
['] bw2-selftest is-selftest

end0
