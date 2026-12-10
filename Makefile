# Insert Coin - Switch edition.
#   make            build/InsertCoin.nro   (needs devkitPro: devkitA64, libnx, switch-tools)
# The shared code is the engine/ submodule (Insert-Coin-Consoles):
#   git clone --recursive ...   or   git submodule update --init
IC        := engine
include $(IC)/common.mk

DEVKITPRO ?= /opt/devkitpro
export DEVKITPRO
LIBNX     ?= $(DEVKITPRO)/libnx
TOOLS     := $(DEVKITPRO)/tools/bin
A64       := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-
OUT       := build

ARCH    := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
CFLAGS  := -g -O2 -ffunction-sections -fno-strict-aliasing $(ARCH) $(WARN) \
           -D__SWITCH__ -DIC_SWITCH -DIC_ARGON2_WORKERS $(LIBDEFS) -I$(LIBNX)/include $(INCS)
LDFLAGS := -specs=$(LIBNX)/switch.specs -g $(ARCH) -Wl,-Map,$(OUT)/InsertCoin.map
OBJ     := $(patsubst %.c,$(OUT)/nx/%.o,$(CORE) $(APP) src/plat_nx.c)

all: $(OUT)/InsertCoin.nro

$(IC)/common.mk:
	@echo "engine/ is empty: run  git submodule update --init" && false

$(OUT)/nx/%.o: %.c $(HDRS)
	@mkdir -p $(dir $@)
	$(A64)gcc $(CFLAGS) -c -o $@ $<

$(OUT)/InsertCoin.elf: $(OBJ)
	$(A64)gcc $(LDFLAGS) -o $@ $(OBJ) -L$(LIBNX)/lib -lnx -lm

$(OUT)/InsertCoin.nacp: $(IC)/src/version.h
	$(TOOLS)/nacptool --create "$(APP_TITLE)" "$(APP_AUTHOR)" "$(APP_VERSION)" $@

$(OUT)/InsertCoin.nro: $(OUT)/InsertCoin.elf $(OUT)/InsertCoin.nacp icon.jpg
	$(TOOLS)/elf2nro $< $@ --icon=icon.jpg --nacp=$(OUT)/InsertCoin.nacp

clean:
	rm -rf $(OUT)

.PHONY: all clean
