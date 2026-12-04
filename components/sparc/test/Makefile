# The SPARC core's tests (make -C components/sparc/test):
#   make            the library for diff.py and the round trip, the programs
#   make test       all of them (needs LLVM's SPARC assembler and, for diff.py, Unicorn)
SPARC   := ..
BUILD   := build
CFLAGS  := -O2 -g -Wall -Wextra -Wno-unused-parameter -I$(SPARC)/include
LLVM    ?= /usr/lib/llvm-18/bin
PYTHON  ?= python3

all: $(BUILD)/libsparcshim.so

$(BUILD)/libsparcshim.so: shim.c $(SPARC)/sparc.c $(SPARC)/sparc_dis.c $(SPARC)/include/sparc.h
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -shared -fPIC shim.c $(SPARC)/sparc.c $(SPARC)/sparc_dis.c -o $@

test: all
	$(PYTHON) -I programs.py --llvm $(LLVM) --lib $(BUILD)/libsparcshim.so
	$(PYTHON) -I roundtrip.py --llvm $(LLVM) --lib $(BUILD)/libsparcshim.so
	$(PYTHON) -I diff.py --lib $(BUILD)/libsparcshim.so

clean:
	rm -rf $(BUILD)
