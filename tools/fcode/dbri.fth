\ SUNW,DBRIe SBus FCode PROM (esp32sun, MIT licence), not Sun's.
\
\ Declares the onboard AT&T T5900FC DBRI rev e audio/ISDN controller on the
\ SPARCstation 20 so OpenBoot 2.25 creates the SUNW,DBRIe device node and
\ Solaris 2.6 attaches the dbri + mmcodec (CS4215) audio driver.
\
\   tools/fcode.py tools/fcode/dbri.fth -c components/sun4m/fcode_dbri.h fcode_dbri

hex
fcode-version1

" SUNW,DBRIe" name
" audio" device-type
" esp32sun,dbri" model

h# 10000 constant regs-offset
h#   100 constant /regs

my-address regs-offset +  my-space  xdrphys  /regs xdrint xdr+  " reg" attribute
9 0 intr
9 xdrint " interrupts" attribute
h# 3f xdrint " burst-sizes" attribute

end0
