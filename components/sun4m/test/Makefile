# sun4m unit tests (make -C components/sun4m/test test)
SUN4M   := ..
SUN4C   := ../../sun4c
SPARC   := ../../sparc
Z8530   ?= ../../../../esp32emu/components/z8530
SCSI    ?= ../../../../esp32emu/components/scsi
AM7990  ?= ../../../../esp32emu/components/am7990
BUILD   := build
CFLAGS  := -O2 -g -Wall -Wextra -Wno-unused-parameter \
           -I$(SUN4M)/include -I$(SUN4C)/include -I$(SPARC)/include \
           -I$(Z8530)/include -I$(SCSI)/include -I$(AM7990)/include
SRCS    := $(SUN4M)/sun4m.c $(SUN4M)/srmmu.c $(SUN4M)/dbri.c \
           $(AM7990)/am7990.c $(SUN4C)/am79c30.c $(SUN4C)/i82072.c \
           $(SUN4C)/mk48t02.c $(SUN4C)/ncr53c90.c $(SUN4C)/s4dma.c \
           $(SUN4C)/sbusfb.c $(SUN4C)/sunkbd.c \
           $(SPARC)/sparc.c $(SPARC)/sparc_dis.c \
           $(Z8530)/z8530.c $(SCSI)/scsi.c

all: $(BUILD)/srmmu_test $(BUILD)/sun4m_test

$(BUILD)/srmmu_test: srmmu_test.c $(SUN4M)/srmmu.c $(SUN4M)/include/srmmu.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) srmmu_test.c $(SUN4M)/srmmu.c -o $@

$(BUILD)/sun4m_test: sun4m_test.c $(SRCS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) sun4m_test.c $(SRCS) -lm -o $@

test: all
	$(BUILD)/srmmu_test
	$(BUILD)/sun4m_test

clean:
	rm -rf $(BUILD)

.PHONY: all test clean
