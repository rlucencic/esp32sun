# The sun4c machine's tests (make -C components/sun4c/test test): test PROMs
# assembled by LLVM (clang's preprocessor, llvm-mc for SPARC V7, no linker:
# the PROMs are written for address 0), run by machine_test.
SPARC   := ../../sparc
SUN4C   := ..
Z8530   := ../../../../esp32emu/components/z8530
SCSI    := ../../../../esp32emu/components/scsi
AM7990  := ../../../../esp32emu/components/am7990
BUILD   := build
LLVM    ?= /usr/lib/llvm-18/bin
CFLAGS  := -O2 -g -Wall -Wextra -Wno-unused-parameter -I$(SUN4C)/include -I$(SPARC)/include -I$(Z8530)/include -I$(SCSI)/include -I$(AM7990)/include
SRCS    := machine_test.c $(wildcard $(SUN4C)/*.c) $(AM7990)/am7990.c $(Z8530)/z8530.c $(SCSI)/scsi.c $(SPARC)/sparc.c
HDRS    := $(wildcard $(SUN4C)/include/*.h) $(AM7990)/include/am7990.h $(Z8530)/include/z8530.h $(SCSI)/include/scsi.h $(SPARC)/include/sparc.h
PROMS   := $(patsubst %.S,$(BUILD)/%.bin,$(wildcard t_*.S))

all: $(BUILD)/machine_test $(BUILD)/chips_test $(PROMS)

CHIPS   := $(Z8530)/z8530.c $(SCSI)/scsi.c $(SUN4C)/mk48t02.c $(SUN4C)/i82072.c $(SUN4C)/s4dma.c $(SUN4C)/ncr53c90.c $(AM7990)/am7990.c $(SUN4C)/am79c30.c $(SUN4C)/diskcache.c $(SUN4C)/sunos.c $(SUN4C)/sbusfb.c $(SUN4C)/sunkbd.c $(SUN4C)/machine.c $(SUN4C)/sun4c.c $(SPARC)/sparc.c

$(BUILD)/chips_test: chips_test.c $(CHIPS) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) chips_test.c $(CHIPS) -o $@

$(BUILD)/machine_test: $(SRCS) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SRCS) -o $@

$(BUILD)/%.bin: %.S prom.h
	@mkdir -p $(BUILD)
	$(LLVM)/clang -E -P -x assembler-with-cpp $< -o $(BUILD)/$*.s
	$(LLVM)/llvm-mc -triple=sparc -mcpu=v7 -filetype=obj $(BUILD)/$*.s -o $(BUILD)/$*.o
	$(LLVM)/llvm-objcopy -O binary -j .text $(BUILD)/$*.o $@

test: all
	$(BUILD)/chips_test
	$(BUILD)/machine_test $(BUILD)

clean:
	rm -rf $(BUILD)

.PHONY: all test clean
