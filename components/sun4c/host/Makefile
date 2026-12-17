# The sun4c machine on the host: make -C components/sun4c/host
#   build/sun_host <boot PROM> [milliseconds]   (see host_main.c)
SPARC   := ../../sparc
SUN4C   := ..
Z8530   := ../../../../esp32emu/components/z8530
SCSI    := ../../../../esp32emu/components/scsi
TERM    := ../../../../esp32emu/components/term
USERNET := ../../../../esp32emu/components/usernet
AM7990  := ../../../../esp32emu/components/am7990
BUILD   := build
CFLAGS  := -O2 -g -Wall -Wextra -Wno-unused-parameter -I$(SUN4C)/include -I$(SPARC)/include -I$(Z8530)/include -I$(SCSI)/include -I$(TERM)/include -I$(USERNET)/include -I$(AM7990)/include
SRCS    := host_main.c $(wildcard $(SUN4C)/*.c) $(Z8530)/z8530.c $(SCSI)/scsi.c $(wildcard $(TERM)/*.c) $(SPARC)/sparc.c $(SPARC)/sparc_dis.c $(USERNET)/usernet.c $(AM7990)/am7990.c
HDRS    := $(wildcard $(SUN4C)/include/*.h) $(Z8530)/include/z8530.h $(SCSI)/include/scsi.h $(TERM)/include/term.h $(SPARC)/include/sparc.h $(USERNET)/include/usernet.h $(AM7990)/include/am7990.h

$(BUILD)/sun_host: $(SRCS) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SRCS) -o $@

clean:
	rm -rf $(BUILD)

.PHONY: clean
