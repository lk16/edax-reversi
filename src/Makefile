#
# makefile to Compile Edax
#
# Copyright 1998 - 2025
# Richard Delorme
# Version 4.7
#

# Default settings
BIN = ../bin
LIBS = -lm
PGO = echo

ifeq ($(BUILD),)
	BUILD = optimize
endif

ifeq ($(OS),)
	OS = linux
endif

ifeq ($(OS),win)
	OS = windows
endif

ifeq ($(CC),)
	CC=clang
endif

ifeq ($(CC),cc)
	CC=clang
endif

#clang
ifeq ($(CC),clang)
	CFLAGS = -std=c17 -pedantic -W -Wall -Wextra -D_GNU_SOURCE=1
	PGO_GEN = -fprofile-instr-generate
	PGO_USE = -fprofile-instr-use=edax.profdata
	PGO = llvm-profdata merge -output=edax.profdata $(BIN)/*.profraw


	ifeq ($(OS),win)
		OS = windows
	endif

	ifeq ($(BUILD),optimize)
		CFLAGS += -O3 -flto -ffast-math -fomit-frame-pointer -DNDEBUG
	else ifeq ($(BUILD),profile)
		CFLAGS += -O2 -g -DNDEBUG -fno-inline-functions
	else ifeq ($(BUILD),coverage)
		CFLAGS += -O2 -fprofile-instr-generate -fcoverage-mapping -mllvm -runtime-counter-relocation -DNDEBUG
	else ifeq ($(BUILD),debug)
		CFLAGS += -O0 -g -DDEBUG
	else ifeq ($(BUILD),tsan)
		CFLAGS += -O0 -g -fsanitize=thread
	else ifeq ($(BUILD),asan)
		CFLAGS += -O0 -g -fsanitize=address
	endif

	CFLAGS += -march=$(ARCH)

	ifneq ($(TUNE),)
		CFLAGS += -mtune=$(TUNE)
	endif

	ifeq ($(OS),osx)
		CFLAGS += -mdynamic-no-pic
	endif
endif

#icx (intel compiler)
ifeq ($(CC),icx)
	CFLAGS = -std=c17 -W -Wall -Wextra -pedantic -D_GNU_SOURCE=1
	PGO_GEN = -fprofile-instr-generate
	PGO_USE = -fprofile-instr-use=edax.profdata
	PGO = llvm-profdata merge -output=edax.profdata $(BIN)/*.profraw
	ifeq ($(BUILD),optimize)
		CFLAGS += -O3 -flto -DNDEBUG
	else ifeq ($(BUILD),profile)
		CFLAGS += -O3 -flto -fno-inline -DNDEBUG
	else ifeq ($(BUILD),coverage)
		CFLAGS += -O2 -fprofile-instr-generate -fcoverage-mapping -mllvm -runtime-counter-relocation -DNDEBUG
	else ifeq ($(BUILD),debug)
		CFLAGS += -O0 -g -DDEBUG
	else ifeq ($(BUILD),tsan)
		CFLAGS += -O0 -g -fsanitize=thread
	else ifeq ($(BUILD),asan)
		CFLAGS += -O0 -g -fsanitize=address
	endif

	CFLAGS += -march=$(ARCH)
endif


# gcc
ifeq ($(CC),gcc)
	CFLAGS = -std=c17 -pedantic -W -Wall -Wextra -pipe -D_GNU_SOURCE=1
	PGO_GEN = -fprofile-generate
	PGO_USE = -fprofile-correction -fprofile-use

	ifeq ($(BUILD),optimize)
		CFLAGS += -Ofast -fwhole-program -flto=auto -fomit-frame-pointer -DNDEBUG
	endif
	ifeq ($(BUILD),profile)
		CFLAGS += -O2 -inline-level=0 -g -DNDEBUG
	endif
	ifeq ($(BUILD),coverage)
		CFLAGS += -O2 -fcov -g -DNDEBUG
	endif
	ifeq ($(BUILD),debug)
		CFLAGS += -O0 -g -DDEBUG
	endif
	ifeq ($(BUILD),tsan)
		CFLAGS += -O0 -g -fsanitize=thread
	endif
	ifeq ($(BUILD),asan)
		CFLAGS += -O0 -g -fsanitize=address
	endif

	CFLAGS += -march=$(ARCH)

	ifneq ($(TUNE),)
		CFLAGS += -mtune=$(TUNE)
	endif

	ifeq ($(OS),osx)
		CFLAGS += -mdynamic-no-pic
	endif
	ifeq ($(OS),windows)
		CFLAGS += -D__USE_MINGW_ANSI_STDIO
	endif

endif

#EXE & LIBS
# A -mtune= choice does not change the ISA, only the scheduling model, so two
# TUNE values give two different binaries for the same ARCH. Suffix the name
# with it so per-cluster builds (e.g. big.LITTLE) do not overwrite each other.
# TUNE empty => name is exactly as it has always been.
ARCHNAME = $(ARCH)$(if $(TUNE),-$(TUNE))

ifeq ($(OS),linux)
	EXE = lEdax-$(ARCHNAME)
 	LIBS += -lrt
endif
ifeq ($(OS),android)
	EXE = aEdax-$(ARCHNAME)
endif
ifeq ($(OS),windows)
	EXE = wEdax-$(ARCHNAME).exe
	LIBS += -lws2_32
endif
ifeq ($(OS),osx)
	EXE = mEdax-$(ARCHNAME)
endif

#SRC
SRC= bit.c board.c move.c crc32c.c hash.c ybwc.c eval.c endgame.c midgame.c root.c search.c \
book.c opening.c game.c base.c perft.c obftest.c util.c event.c histogram.c \
stats.c options.c play.c ui.c edax.c cassio.c gtp.c ggs.c nboard.c xboard.c main.c

# RULES
help:
	@echo ""
	@echo "To compile Edax:"
	@echo ""
	@echo "[CC=compiler] make target [ARCH=cpu] [TUNE=core] [OS=os] [DFLAGS=-Dopt]"
	@echo ""
	@echo "Targets:"
	@echo "   build      Build optimized version"
	@echo "   pgo-build  Build PGO-optimized version"
	@echo "   debug      Build debug version."
	@echo "   clean      Clean up."
	@echo "   help*      Print this message"
	@echo ""
	@echo "   rk3399          ARM build for Rockchip RK3399 (Radxa Rock 4),"
	@echo "                   recommended: armv8-a + hardware CRC32, generic tuning"
	@echo "   rk3399-a72      ... same ISA, scheduled for the Cortex-A72 big cores"
	@echo "   rk3399-a53      ... same ISA, scheduled for the Cortex-A53 LITTLE cores"
	@echo "   rk3399-all      Build all three of the above"
	@echo ""
	@echo "Archs:"
	@echo " x86-64-v4       x64 with sse2, avx, sse4 & popcount & avx2 & avx512 support"
	@echo " x86-64-v3       x64 with sse2, avx, sse4 & popcount & avx2 support"
	@echo " x86-64-v2       with sse2, avx, sse4 & popcount support"
	@echo " x86-64          x64 with sse2 support"
	@echo " armv8-a         ARM v8-a"
	@echo " armv8-a+crc     ARM v8-a plus the optional ARMv8.0 CRC32 extension."
	@echo "                 Replaces the 4 KB software CRC32C table in board hashing"
	@echo "                 with 2 crc32cx instructions. Cortex-A53/A55/A57/A72/A73"
	@echo "                 and every later core implement it; check for 'crc32' in"
	@echo "                 /proc/cpuinfo before using it."
	@echo " armv8.?-a       ARM v8.?.a with ? = 1, 2, 3, 4, 5, 6, 7 or 8"
	@echo " armv9-a         ARM v9-a"
	@echo " native          Your cpu"
	@echo ""
	@echo "Tune (optional, ARM; scheduling model only, never the ISA):"
	@echo " cortex-a53      schedule for the in-order Cortex-A53"
	@echo " cortex-a72      schedule for the out-of-order Cortex-A72"
	@echo "                 Prefer ARCH=<baseline> TUNE=<core> over -mcpu=<core>:"
	@echo "                 clang's -mcpu=cortex-a53/a72 also asserts the optional"
	@echo "                 AES/SHA2 crypto extensions, which edax never uses."
	@echo "                 clang rejects gcc's big.LITTLE 'cortex-a72.cortex-a53'."
	@echo "                 The binary name gains a -<TUNE> suffix when TUNE is set."
	@echo ""
	@echo "Oses:"
	@echo "   linux*"
	@echo "   windows"
	@echo "   osx"
	@echo "   android"
	@echo ""
	@echo "* default setting"

build:
	@echo "building edax..."
	$(CC) $(CFLAGS) $(DFLAGS) all.c -o $(BIN)/$(EXE) $(LIBS)

pgo-build:
	@echo "building edax with pgo..."
	$(MAKE) clean
	$(CC) $(CFLAGS) $(PGO_GEN) $(DFLAGS) all.c -o $(BIN)/$(EXE) $(LIBS)
	cd $(BIN); LLVM_PROFILE_FILE=bench.profraw $(EXE) -l 60 -bench 10 -n 1
	cd $(BIN); LLVM_PROFILE_FILE=solve.profraw $(EXE) -l 60 -solve problem/fforum-20-39.obf -n 4
	-cd $(BIN); LLVM_PROFILE_FILE=autoplay.profraw $(EXE) -l 18 -auto-store on -auto-start on -repeat 2 -auto-quit on -mode 2 -book-file book.pgo
	cd $(BIN); LLVM_PROFILE_FILE=count-games.profraw $(EXE) count games 8
	cd $(BIN); LLVM_PROFILE_FILE=count-positions.profraw $(EXE) count positions 8
	cd $(BIN); LLVM_PROFILE_FILE=count-shapes.profraw $(EXE) count shapes 8
	@echo "F5F4G3D6C4D3C6B5D7D8E6" > $(BIN)/pgo-load.txt;
	cd $(BIN); LLVM_PROFILE_FILE=base.profraw $(EXE) -l 18 -n 4 -complete pgo-load.txt pgo-save.txt
	@rm -f $(BIN)/book.pgo $(BIN)/book.pgo.store $(BIN)/pgo-load.txt $(BIN)/pgo-save.txt
	$(PGO)
	$(CC) $(CFLAGS) $(PGO_USE) $(DFLAGS) all.c -o $(BIN)/$(EXE) $(LIBS)

pgo-rebuild:
	@echo "rebuilding edax with pgo..."
	$(CC) $(CFLAGS) $(PGO_USE) all.c -o $(BIN)/$(EXE) $(LIBS)

prof:
	@echo "building edax for profiling..."
	make ARCH=$(ARCH) OS=$(OS) BUILD=profile build

cov:
	@echo "building edax for coverage..."
	make ARCH=$(ARCH) OS=$(OS) BUILD=coverage build

debug:
	make ARCH=$(ARCH) OS=$(OS) BUILD=debug build

android:
	$(MAKE) build ARCH=armv8 OS=android CC='arm-linux-androideabi-gcc'

# Rockchip RK3399 (Radxa Rock 4B/4C/4C+): 2x Cortex-A72 + 4x Cortex-A53.
# Both clusters are ARMv8.0-A, so there is no ARMv8.1+ baseline to raise:
# no LSE, no dotprod, no SVE. Do NOT add +lse here -- clang accepts
# -march=armv8-a+crc+lse silently and then emits swpa/ldaddal, which SIGILL
# on this chip. The one optional ARMv8.0 extension both clusters do have and
# that edax actually uses is CRC32, hence armv8-a+crc.
# See docs/arm-tuning.md for what to measure and in what order.
rk3399:
	$(MAKE) build ARCH=armv8-a+crc OS=$(OS)

rk3399-a72:
	$(MAKE) build ARCH=armv8-a+crc TUNE=cortex-a72 OS=$(OS)

rk3399-a53:
	$(MAKE) build ARCH=armv8-a+crc TUNE=cortex-a53 OS=$(OS)

rk3399-all: rk3399 rk3399-a72 rk3399-a53

clean:
	rm -f pgopti* *.dyn *.gc* *~ *.o *.prof* $(BIN)/*.profraw

default:
	help
