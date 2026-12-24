PROCESSOR := ARM9

TARGET := $(shell basename "$(CURDIR)")

SOURCE := source
BUILD  := build

SUBARCH := -D$(PROCESSOR) -march=armv5te -mtune=arm946e-s -mthumb -mfloat-abi=soft
INCDIRS := source source/common source/filesys source/crypto source/fatfs source/nand source/virtual source/game source/gamecart source/lodepng source/lua source/qrcodegen source/system source/utils
INCLUDE := $(foreach dir,$(INCDIRS),-I"$(shell pwd)/$(dir)")

ASFLAGS += $(SUBARCH) $(INCLUDE)
CFLAGS  += $(SUBARCH) $(INCLUDE) -fno-builtin-memcpy -flto=auto
LDFLAGS += $(SUBARCH) -Wl,--use-blx,-Map,$(TARGET).map -flto=auto
LIBS    += -lm

include ../Makefile.common
include ../Makefile.build

# Splitting arm9.elf leaves empty segments behind, which objcopy always warns about.
# Drop that one message and keep everything else, including the exit status.
split_elf = @log=$$($(OBJCOPY) -O elf32-littlearm $(1) $< $@ 2>&1); status=$$?; \
	if [ -n "$$log" ]; then printf '%s\n' "$$log" | grep -v 'empty loadable segment' >&2; fi; exit $$status

arm9_data.elf: arm9.elf
	$(call split_elf,-j .rodata* -j .data* -j .bss*)

arm9_code.elf: arm9.elf
	$(call split_elf,-j .text* -j .vectors*)
