\ The cgsix (GX) card's FCode PROM: our own (esp32sun, MIT licence), not Sun's.
\
\ An accelerated 8-bit SBus framebuffer of 1152 x 900 as the boot PROM,
\ SunOS, Solaris and NetBSD know Sun's cgsix (GX): Brooktree Bt458 RAMDAC
\ at 0x200000, FHC at 0x300000, THC (timing & hardware cursor) at 0x301000
\ (THC_MISC at +0x818), FBC (2D GX accelerator) at 0x700000, and 1 MB VRAM
\ at 0x800000. OpenBoot 1 FCodes only, as cgthree.fth.
\
\   tools/fcode.py tools/fcode/cgsix.fth -c components/sun4c/fcode_cgsix.h fcode_cgsix

hex
fcode-version1

" cgsix" name
" display" device-type
" esp32sun,cgsix" model

d# 1152 constant fb-width
d#  900 constant fb-height
h# 20.0000 constant dac-offset   h#      20 constant /dac
h# 30.1000 constant thc-offset   h#    1000 constant /thc
h# 80.0000 constant fb-offset    h# 10.0000 constant /fb

my-address my-space xdrphys  fb-offset /fb +  xdrint xdr+  " reg" attribute
5 0 intr
5 xdrint " interrupts" attribute

fb-width  xdrint " width" attribute
fb-height xdrint " height" attribute
8         xdrint " depth" attribute
fb-width  xdrint " linebytes" attribute
1         xdrint " vmsize" attribute

-1 value dac-adr
-1 value thc-adr
-1 value fb-adr

: map-in  ( offset size -- virt )  swap my-address +  swap map-sbus  ;
: thc-misc!  ( val -- )  thc-adr h# 818 + l!  ;
: video-on   ( -- )  h# 00000600 thc-misc!  ;
: video-off  ( -- )  h# 00000200 thc-misc!  ;
: dac!  ( byte reg -- )  dac-adr + c!  ;        \ 0 address, 4 colour map, 8 control
: color!  ( r g b index -- )  0 dac!  rot 4 dac!  swap 4 dac!  4 dac!  ;
: init-dac  ( -- )
   6 0 dac!  h# 73 8 dac!                      \ command: palette + overlays enabled
   4 0 dac!  h# ff 8 dac!                      \ read mask: every plane
   h# ff h# ff h# ff 0 color!                  \ background white
   0 0 0 h# ff color!                          \ text black
   h# 64 h# 41 h# b4 1 color!                  \ Sun logo blue
;

: cg6-install  ( -- )
   dac-offset /dac map-in is dac-adr
   thc-offset /thc map-in is thc-adr
   fb-offset  /fb  map-in is fb-adr
   init-dac
   h# ffe0ffe0 thc-adr h# 8fc + l!             \ hide hardware cursor off-screen
   fb-adr is frame-buffer-adr
   default-font set-font
   frame-buffer-adr xdrint " address" attribute
   fb-width fb-height  over char-width /  over char-height /  fb8-install
   video-on
;

: cg6-remove  ( -- )
   video-off
   fb-adr  /fb  free-virtual   -1 is fb-adr   -1 is frame-buffer-adr
   thc-adr /thc free-virtual   -1 is thc-adr
   dac-adr /dac free-virtual   -1 is dac-adr
;

: cg6-selftest  ( -- failed? )  false  ;

['] cg6-install  is-install
['] cg6-remove   is-remove
['] cg6-selftest is-selftest

end0
