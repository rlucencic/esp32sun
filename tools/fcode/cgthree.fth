\ The cgthree card's FCode PROM: our own (esp32sun, MIT licence), not Sun's.
\
\ An 8-bit SBus framebuffer of 1152 x 900 as the boot PROM, SunOS and
\ NetBSD know Sun's cgthree: the bwtwo's control registers at 0x400000
\ with a Brooktree Bt458 at their start (address +0, colour map +4,
\ control +8, overlay map +0xC; the card hands a word's four bytes to the
\ DAC one after another, the high one first, so single bytes are written
\ here), its memory at 0x800000, a byte a pixel. Written from Sun's SBus
\ Specification B.0 (appendix C) and "Writing FCode 2.0 Programs"
\ (801-5123, chapter 7: its sample display driver's colours, 0 white, 255
\ black, 1 the logo's blue); OpenBoot 1 FCodes only, as bwtwo.fth.
\
\   tools/fcode.py tools/fcode/cgthree.fth -c components/sun4c/fcode_cgthree.h fcode_cgthree

hex
fcode-version1

" cgthree" name
" display" device-type
" esp32sun,cgthree" model

d# 1152 constant fb-width
d#  900 constant fb-height
h# 40.0000 constant ctl-offset   h#      20 constant /ctl
h# 80.0000 constant fb-offset    h# 10.0000 constant /fb        \ 900 lines of 1152 bytes in 1 MB

my-address my-space xdrphys  fb-offset /fb +  xdrint xdr+  " reg" attribute
5 0 intr
5 xdrint " interrupts" attribute

fb-width  xdrint " width" attribute
fb-height xdrint " height" attribute
8         xdrint " depth" attribute
fb-width  xdrint " linebytes" attribute

-1 value ctl-adr
-1 value fb-adr

: map-in  ( offset size -- virt )  swap my-address +  swap map-sbus  ;
: ctl!  ( byte reg -- )  ctl-adr + c!  ;
: video-on   ( -- )  h# 60 h# 10 ctl!  ;
: video-off  ( -- )  h# 20 h# 10 ctl!  ;
: dac!  ( byte reg -- )  ctl!  ;                \ 0 address, 4 colour map, 8 control
: color!  ( r g b index -- )  0 dac!  rot 4 dac!  swap 4 dac!  4 dac!  ;
: init-dac  ( -- )
   6 0 dac!  h# 73 8 dac!                      \ command: the palette, overlays enabled
   4 0 dac!  h# ff 8 dac!                      \ read mask: every plane
   h# ff h# ff h# ff 0 color!                  \ the background white
   0 0 0 h# ff color!                          \ the text black
   h# 64 h# 41 h# b4 1 color!                  \ the logo's blue
;

: cg3-install  ( -- )
   ctl-offset /ctl map-in is ctl-adr
   fb-offset /fb map-in is fb-adr
   init-dac
   fb-adr is frame-buffer-adr
   default-font set-font
   frame-buffer-adr xdrint " address" attribute
   fb-width fb-height  over char-width /  over char-height /  fb8-install
   video-on
;

: cg3-remove  ( -- )
   video-off
   fb-adr /fb free-virtual    -1 is fb-adr  -1 is frame-buffer-adr
   ctl-adr /ctl free-virtual  -1 is ctl-adr
;

: cg3-selftest  ( -- failed? )  false  ;

['] cg3-install  is-install
['] cg3-remove   is-remove
['] cg3-selftest is-selftest

end0
