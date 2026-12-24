#---------------------------------------------------------------------------------
# tcpctr - 3DS sysmodule TCP debugger
#---------------------------------------------------------------------------------
.SUFFIXES:

ifeq ($(strip $(DEVKITARM)),)
$(error "Please set DEVKITARM in your environment. export DEVKITARM=<path to>devkitARM")
endif

TOPDIR ?= $(CURDIR)
include $(DEVKITARM)/3ds_rules

#---------------------------------------------------------------------------------
# Build configuration
#---------------------------------------------------------------------------------
TARGET       := tcpctr
BUILD        := build
SOURCES      := source
INCLUDES     := include
RSF          := sysmodule.rsf
SYSMODULE_ID := 000401300000DA02
CXI          := $(SYSMODULE_ID).cxi
CIA          := $(SYSMODULE_ID).cia
LAUNCHER_DIR := tools/launcher

#---------------------------------------------------------------------------------
# Options for code generation
#---------------------------------------------------------------------------------
ARCH     := -march=armv6k -mtune=mpcore -mfloat-abi=hard -mtp=soft

CFLAGS   := -g -Wall -Wextra -O2 -mword-relocations -ffunction-sections $(ARCH)
CFLAGS   += $(INCLUDE) -D__3DS__

ASFLAGS  := -g $(ARCH)
LDFLAGS  = -specs=3dsx.specs -g $(ARCH) -Wl,-Map,$(notdir $*.map) -Wl,--defsym=__stacksize__=0x40000
LIBS     := -lctru -lm

LIBDIRS  := $(CTRULIB)

#---------------------------------------------------------------------------------
ifneq ($(BUILD),$(notdir $(CURDIR)))
#---------------------------------------------------------------------------------
export OUTPUT   := $(CURDIR)/$(TARGET)
export TOPDIR   := $(CURDIR)
export VPATH    := $(foreach dir,$(SOURCES),$(CURDIR)/$(dir))
export DEPSDIR  := $(CURDIR)/$(BUILD)

CFILES := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
SFILES := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.s)))

export LD := $(CC)
export OFILES     := $(CFILES:.c=.o) $(SFILES:.s=.o)
export LIBPATHS   := $(foreach dir,$(LIBDIRS),-L$(dir)/lib)
export INCLUDE    := $(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
                     $(foreach dir,$(LIBDIRS),-I$(dir)/include) \
                     -I$(CURDIR)/$(BUILD)

.PHONY: all clean cxi cia launcher release

all: $(TARGET).elf

# Package the ELF as a Luma3DS external sysmodule CXI (requires makerom).
cxi: $(CXI)

$(CXI): $(TARGET).elf $(RSF)
	@makerom -f ncch -nocodepadding -o $@ -rsf $(RSF) -elf $<

# Package the same ELF as an installable CIA (FBI -> sysNAND/EmuNAND).
cia: $(CIA)

$(CIA): $(TARGET).elf $(RSF)
	@makerom -f cia -nocodepadding -o $@ -rsf $(RSF) -elf $<

# Build the 3dsx homebrew launcher that starts the sysmodule via pm:app.
launcher:
	@$(MAKE) --no-print-directory -C $(LAUNCHER_DIR)

# Build every deliverable at once.
release: cxi cia launcher

$(BUILD):
	@mkdir -p $@

clean:
	@rm -fr $(BUILD) $(TARGET).elf $(TARGET).map $(TARGET).lst $(CXI) $(CIA)
	@$(MAKE) --no-print-directory -C $(LAUNCHER_DIR) clean

$(TARGET).elf: $(BUILD)
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile $(OUTPUT).elf

else
#---------------------------------------------------------------------------------
# Sub-make (runs inside $(BUILD))
#---------------------------------------------------------------------------------
$(OUTPUT).elf : $(OFILES)

$(OFILES) : $(HFILES)

#---------------------------------------------------------------------------------
endif
