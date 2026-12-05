# SPDX-License-Identifier: MPL-2.0
#
# The full-system PowerPC core as programs on the development machine: the same sources the kernel
# compiles (emu68/src/ppcsys), built natively. `make test VECTORS=dir` runs the instruction tests
# against a directory holding ppcinttests.csv and ppcfloattests.csv (DingusPPC's cpu/ppc/test, GPL-3.0:
# used as test data only, never copied into this repository).

EMU68 := ../../emu68
BUILD := ../../build/ppchost
CXX ?= c++
CXXFLAGS := -std=c++17 -O2 -g -Wall -Wextra -Werror -fno-exceptions -fno-rtti -fno-strict-aliasing \
            -ffp-contract=off -I$(EMU68)/include

CORE := $(EMU68)/src/ppcsys/cpu.cpp $(EMU68)/src/ppcsys/cpu_fpu.cpp $(EMU68)/src/ppcsys/mmu.cpp \
        $(EMU68)/src/ppcsys/unwind.cpp $(EMU68)/src/ppcsys/jit.cpp $(EMU68)/src/ppcsys/jit_translate.cpp
HEADERS := $(wildcard $(EMU68)/include/emu68/ppc/*.hpp) jit_host.hpp

MACHINE := $(EMU68)/src/ppcsys/gossamer.cpp $(EMU68)/src/ppcsys/grackle.cpp $(EMU68)/src/ppcsys/heathrow.cpp \
           $(EMU68)/src/ppcsys/via_cuda.cpp $(EMU68)/src/ppcsys/adb.cpp $(EMU68)/src/ppcsys/i2c_devices.cpp \
           $(EMU68)/src/ppcsys/nvram.cpp $(EMU68)/src/ppcsys/escc.cpp $(EMU68)/src/ppcsys/mesh.cpp \
           $(EMU68)/src/ppcsys/dbdma.cpp $(EMU68)/src/ppcsys/ata.cpp $(EMU68)/src/ppcsys/atapi.cpp \
           $(EMU68)/src/ppcsys/ati_rage.cpp $(EMU68)/src/ppcsys/display_card.cpp

all: $(BUILD)/test_cpu $(BUILD)/run_rom $(BUILD)/run_gossamer $(BUILD)/test_disk $(BUILD)/test_mesh $(BUILD)/test_rage

$(BUILD)/run_gossamer: run_gossamer.cpp $(CORE) $(MACHINE) $(HEADERS)
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) -o $@ run_gossamer.cpp $(CORE) $(MACHINE)

$(BUILD)/run_rom: run_rom.cpp $(CORE) $(HEADERS)
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) -o $@ run_rom.cpp $(CORE)

$(BUILD)/test_cpu: test_cpu.cpp $(CORE) $(HEADERS)
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) -o $@ test_cpu.cpp $(CORE)

# The IDE channels and their DBDMA engine, driven without a guest
$(BUILD)/test_disk: test_disk.cpp $(CORE) $(MACHINE) $(HEADERS)
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) -o $@ test_disk.cpp $(CORE) $(MACHINE)

# MESH, the SCSI cell, driven without a guest against a target of the test's own
$(BUILD)/test_mesh: test_mesh.cpp $(CORE) $(MACHINE) $(HEADERS)
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) -o $@ test_mesh.cpp $(CORE) $(MACHINE)

# The display's drawing engine, driven without a guest, into a small surface of video RAM
$(BUILD)/test_rage: test_rage.cpp $(CORE) $(MACHINE) $(HEADERS)
	@mkdir -p $(BUILD)
	$(CXX) $(CXXFLAGS) -o $@ test_rage.cpp $(CORE) $(MACHINE)

test-rage: $(BUILD)/test_rage
	$(BUILD)/test_rage

test-mesh: $(BUILD)/test_mesh
	$(BUILD)/test_mesh

test-disk: $(BUILD)/test_disk
	$(BUILD)/test_disk

test: $(BUILD)/test_cpu
	$(BUILD)/test_cpu $(VECTORS)

clean:
	rm -rf $(BUILD)

.PHONY: all test test-disk test-mesh test-rage clean
