# A SPARC integer unit (V7, V8's instructions as an option): platform
# independent; tests in test/
idf_component_register(SRCS "sparc.c" "sparc_dis.c" "sparc_dbg.c"
                       INCLUDE_DIRS "include"
                       PRIV_REQUIRES emudbg
                       LDFRAGMENTS linker.lf)

# The emulation loop: jump tables for the switches (the IDF turns them off
# for code that may run with the flash cache disabled; the emulation task
# never does)
target_compile_options(${COMPONENT_LIB} PRIVATE -O2 -fjump-tables -ftree-switch-conversion)
