# The boot PROM (not in git)

Sun's SPARCstation 1 boot PROM is Sun's (now Oracle's) and has never been
released for free use. Put a dump of your own machine's EPROM (128 KB) here
as `ss1v29.rom` (or `SS1V29.ROM`): `idf.py flash` writes it to the
`prom_ss1` partition. Version 2.9 is the last; archive.org's
`sunshack_bootroms` item keeps a copy (`ss1_v2.9.tar.gz`, CRC-32 E3F103A9).
