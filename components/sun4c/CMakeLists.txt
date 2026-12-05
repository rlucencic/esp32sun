# Sun's sun4c workstations (the SPARCstation 1): platform independent;
# tests in test/, a host runner in host/
idf_component_register(SRCS "sun4c.c" "machine.c" "mk48t02.c" "i82072.c" "s4dma.c" "ncr53c90.c"
                            "am7990.c" "am79c30.c" "diskcache.c" "sunos.c" "sbusfb.c" "sunkbd.c"
                       INCLUDE_DIRS "include"
                       REQUIRES sparc z8530 scsi
                       LDFRAGMENTS linker.lf)
target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -fjump-tables -ftree-switch-conversion)
