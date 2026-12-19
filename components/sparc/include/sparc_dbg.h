#pragma once

#include "emudbg.h"

/* The SPARC adapter for emudbg (sparc_dbg.c): core = sparc_t *, the machine
 * provides peek and poke on emudbg_cpu_t
 */
extern const emudbg_arch_t emudbg_arch_sparc;
