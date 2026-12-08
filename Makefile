# zuzuOS - userland and images on top of the zuzu kernel (zuzu/, a submodule).
#
#   make                     kernel + libraries + programs + initrd
#   make BOARD=virt run      boot under QEMU
#   make smoke / smoke-all   boot and check it came up
#
# Temporary GNU Make build, until the CMake superbuild replaces it. From the
# kernel tree it uses abi/ and common/ for headers and sources, the kernel
# build's own outputs (zuzu.elf, zuzu.img, auto.conf), and, for now, the
# board metadata in bsp/<arch>/<board>/board.mk and the host scripts.
#
# Layout:
#   mk/lib.mk      host helpers, compile_commands
#   mk/user.mk     libraries and programs (zlibc and newlib tiers)
#   mk/image.mk    initrd, SD card, boot partition
#   mk/run.mk      QEMU, smoke, U-Boot

ifneq ($(firstword $(sort 4.0 $(MAKE_VERSION))),4.0)
$(error zuzuOS needs GNU Make >= 4.0, this is $(MAKE_VERSION). On macOS: \
  brew install make, then build with `gmake`)
endif

ARCH  ?= arm
BOARD ?= vexpress-a15
# local.mk (untracked) may point ZUZU at a sibling checkout, e.g. ZUZU := ../zuzu.
-include local.mk
ZUZU  ?= zuzu

.DEFAULT_GOAL := all

ifeq ($(wildcard $(ZUZU)/Makefile),)
$(error $(ZUZU)/ is empty: git submodule update --init $(ZUZU))
endif

include $(ZUZU)/arch/$(ARCH)/arch.mk
include mk/lib.mk

ifeq ($(filter $(BOARD),$(BOARDS)),)
$(error unknown BOARD '$(BOARD)' for ARCH '$(ARCH)'; valid boards: $(BOARDS))
endif

# ---- paths ------------------------------------------------------------------------
BOARD_DIR    := boards/$(ARCH)/$(BOARD)
KBOARD_DIR   := $(ZUZU)/bsp/$(ARCH)/$(BOARD)
O             = build/$(ARCH)-$(BOARD)
K             = $(ZUZU)/build/$(ARCH)-$(BOARD)

# Kernel artifacts, built by the kernel's own make.
TARGET = $(K)/zuzu.elf
IMG    = $(K)/zuzu.img

# Board metadata (CPUFLAGS_, DTB_, QEMU_*_, SMOKE_*_, BOOT_FILES_) is written
# relative to the kernel tree.
include $(KBOARD_DIR)/board.mk
DTB_FILE   = $(ZUZU)/$(DTB_$(BOARD))
BOOT_FILES = $(patsubst bsp/%,$(ZUZU)/bsp/%,$(patsubst scripts/%,$(ZUZU)/scripts/%,$(BOOT_FILES_$(BOARD))))

CPUFLAGS = $(if $(CPUFLAGS_$(BOARD)),$(CPUFLAGS_$(BOARD)),$(ARCH_CPUFLAGS))

ABI_INCLUDES    = -I$(ZUZU)/abi/include -I$(ZUZU)/abi/arch/$(ARCH)/include
COMMON_INCLUDES = -I$(ZUZU)/common/include -I$(ZUZU)/common/arch/$(ARCH)/include
COMMON_SRC_DIR  = $(ZUZU)/common/src
COMMON_ARCH_SRC_DIR = $(ZUZU)/common/arch/$(ARCH)/src

# ---- kernel ------------------------------------------------------------------------
# The kernel config decides CONFIG_USER_CC_OPT_LEVEL, CONFIG_DEBUG_BUILD and the
# few symbols user code reads (USER_CONFIG_SYMS in mk/user.mk).
KCONFIG_AUTOCONF_MK = $(K)/include/config/auto.conf

no-kernel-goals := clean distclean help
ifeq ($(filter $(no-kernel-goals),$(MAKECMDGOALS)),)
include $(KCONFIG_AUTOCONF_MK)
endif

$(KCONFIG_AUTOCONF_MK):
	@$(MAKE) --no-print-directory -C $(ZUZU) ARCH=$(ARCH) BOARD=$(BOARD) \
	    build/$(ARCH)-$(BOARD)/include/config/auto.conf

.PHONY: kernel menuconfig
kernel:
	@$(MAKE) --no-print-directory -C $(ZUZU) ARCH=$(ARCH) BOARD=$(BOARD) kernel img

menuconfig:
	@$(MAKE) --no-print-directory -C $(ZUZU) ARCH=$(ARCH) BOARD=$(BOARD) menuconfig

$(TARGET) $(IMG): kernel ;

# ---- toolchain ---------------------------------------------------------------------
CROSS   ?= $(ARCH_CROSS)
OBJDUMP  = $(CROSS)objdump

USER_CC      = $(CROSS)gcc
USER_LD      = $(USER_CC)
USER_OBJCOPY = $(CROSS)objcopy
USER_AR      = $(CROSS)ar

# Tier-2 (newlib) needs a toolchain that bundles newlib; see the kernel
# Makefile for the search order. NEWLIB_CROSS may be set to skip it.
_nt := $(ARCH_NEWLIB_TRIPLE)
ifeq ($(origin NEWLIB_CROSS)$(if $(_nt),,none),undefined)
_plain_gcc        := $(shell command -v $(_nt)-gcc 2>/dev/null)
_plain_libc       := $(if $(_plain_gcc),$(shell $(_plain_gcc) -print-file-name=libc.a),)
_plain_has_newlib := $(filter-out libc.a,$(_plain_libc))
ifneq ($(_plain_has_newlib),)
NEWLIB_CROSS := $(_nt)-
else
_agt_bins := $(sort $(wildcard /Applications/ArmGNUToolchain/*/$(_nt)/bin/$(_nt)-gcc) \
                    $(wildcard /usr/local/arm-gnu-toolchain*/bin/$(_nt)-gcc) \
                    $(wildcard /opt/arm-gnu-toolchain*/bin/$(_nt)-gcc) \
                    $(wildcard $(HOME)/arm-gnu-toolchain*/bin/$(_nt)-gcc))
ifneq ($(_agt_bins),)
NEWLIB_CROSS := $(dir $(lastword $(_agt_bins)))$(_nt)-
endif
endif
endif
NEWLIB_CC = $(NEWLIB_CROSS)gcc
NEWLIB_LD = $(NEWLIB_CC)

# Objects depend on this stamp, whose mtime moves only when the flags change.
FLAGS_SIG = $(subst ",,$(subst ',,$(ARCH)|$(BOARD)|$(CROSS)|$(NEWLIB_CROSS)|\
  $(USER_CFLAGS)|$(USER_LDFLAGS)|$(NEWLIB_USER_CFLAGS)|$(NEWLIB_USER_LDFLAGS)))
FLAGS_STAMP = $(O)/.flags

.PHONY: flags-check
$(FLAGS_STAMP): flags-check
	@mkdir -p $(dir $@)
	@printf '%s' '$(FLAGS_SIG)' | cmp -s - $@ 2>/dev/null || \
	    printf '%s' '$(FLAGS_SIG)' > $@

include mk/user.mk
include mk/image.mk
include mk/run.mk

# ---- checks ------------------------------------------------------------------------
# Userspace may not name kernel headers; the include paths only offer abi/,
# common/ and lib/, so this catches a leak before the compiler does.
SEP_DIRS      = lib drivers services shell utils apps tests
SEP_KERNEL_NS = \#include [<"](core|kernel|drivers|klib|generated|config|arch|arch_impl)/

.PHONY: sep-check
sep-check:
	@hits=$$(grep -rnE --include='*.c' --include='*.h' --include='*.S' '$(SEP_KERNEL_NS)' $(SEP_DIRS)); \
	if [ -n "$$hits" ]; then echo "  SEP     userspace includes kernel headers:"; echo "$$hits"; exit 1; fi; \
	echo "  SEP     clean"

DOC_SCOPE  = $(shell grep -vE '^[[:space:]]*(\#|$$)' docs/doc-scope 2>/dev/null)
DOC_UFLAGS = -ffreestanding $(ZLIBC_INCLUDES) $(foreach l,$(ZUZU_LIBS) posix lvgl,$(call lib-inc,$(l))) \
             -include $(USER_CONFIG_H)

.PHONY: doc-check doc-report
doc-check doc-report: $(USER_CONFIG_H)
	@mkdir -p $(O)
	$(file >$(O)/doc-uflags,$(DOC_UFLAGS))
	@ARCH=$(ARCH) sh $(ZUZU)/scripts/doc_check.sh $(O)/doc-uflags $(O)/doc-uflags \
	    $(if $(filter doc-report,$@),$(or $(DIR),$(error doc-report needs DIR=<path>)),$(DOC_SCOPE))

# ---- top level ---------------------------------------------------------------------
.PHONY: all clean distclean help
all: kernel $(ALL_USER_ELFS) $(SD_LIB_ARCHIVES) $(INITRD) links

help:
	@echo 'Usage: $(MAKE) [ARCH=<arch>] [BOARD=<board>] <target>'
	@echo ''
	@echo 'Boards:        $(BOARDS)   (default: $(BOARD))'
	@echo ''
	@echo '  all                 kernel + libraries + programs + initrd (default)'
	@echo '  kernel              zuzu.elf and zuzu.img, via $(ZUZU)/'
	@echo '  menuconfig          configure the kernel for this board'
	@echo '  sdimg               build the SD card image'
	@echo '  run / debug         boot under QEMU'
	@echo '  smoke / smoke-all   boot headless and check it came up'
	@echo '  bootfs / bootimg    stage a boot partition (rpi4)'
	@echo '  sep-check           fail if userspace includes kernel headers'
	@echo '  doc-check           strict docs over docs/doc-scope'
	@echo '  clean               remove build/'

clean:
	@rm -rf build compile_commands.json
	@echo "  CLEAN   build compile_commands.json"

distclean: clean
	@$(MAKE) --no-print-directory -C $(ZUZU) clean

-include $(USER_DEPS)
