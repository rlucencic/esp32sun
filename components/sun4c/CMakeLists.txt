# Sun's sun4c workstations (the SPARCstation 1): platform independent;
# tests in test/, a host runner in host/
idf_component_register(SRCS "sun4c.c" "machine.c" "z8530.c" "mk48t02.c" "i82072.c" "s4dma.c" "ncr53c90.c"
                            "am7990.c"
                       INCLUDE_DIRS "include"
                       REQUIRES sparc)
target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -fjump-tables -ftree-switch-conversion)
