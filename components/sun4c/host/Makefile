# The sun4c machine on the host: make -C components/sun4c/host
#   build/sun_host <boot PROM> [milliseconds]   (see host_main.c)
SPARC   := ../../sparc
SUN4C   := ..
BUILD   := build
CFLAGS  := -O2 -g -Wall -Wextra -Wno-unused-parameter -I$(SUN4C)/include -I$(SPARC)/include
SRCS    := host_main.c $(wildcard $(SUN4C)/*.c) $(SPARC)/sparc.c $(SPARC)/sparc_dis.c
HDRS    := $(wildcard $(SUN4C)/include/*.h) $(SPARC)/include/sparc.h

$(BUILD)/sun_host: $(SRCS) $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) $(SRCS) -o $@

clean:
	rm -rf $(BUILD)

.PHONY: clean
