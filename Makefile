# SPDX-License-Identifier: Apache-2.0

.DEFAULT_GOAL := all
TARGET ?= target
CC = cc
CFLAGS ?= -static -O2 -Wall -Wextra -Werror
LDFLAGS ?= -static
STRIP ?= strip
V ?= 0
Q = $(if $(filter 1,$(V)),,@)
PYTHON_PATH = lib/python
PYTHON = PYTHONPATH="$(CURDIR)/$(PYTHON_PATH)" python3
KERNEL_CONFIGS ?=
KERNEL_ARGS ?=

SELFTESTS += selftest-rig
LINTS += lint-rig
HELP_LINES += "selftest-rig: Run Rig host tests" "lint-rig: Lint Rig Python"
HELP_LINES += "appliance: Build an appliance with APPLIANCE_SRCS"

define rig_guest
$(1): $(patsubst %.c,$(2)/%.o,$(3))
	@mkdir -p $$(dir $$@)
	$$(Q)$$(CC) $$(CFLAGS) $$(LDFLAGS) -o $$@ $$^

$(2)/%.o: %.c
	@mkdir -p $$(dir $$@)
	$$(Q)$$(CC) $$(CFLAGS) -MMD -MP $(4) -c -o $$@ $$<

-include $(patsubst %.c,$(2)/%.d,$(3))
endef

define rig_archive
$(1): $(2)
	$$(Q)$$(PYTHON) -m rig.initramfs --init "$$<" --output "$(3)" --strip "$$(STRIP)"
endef

APPLIANCE_SRCS ?=
APPLIANCE_TARGET ?= $(TARGET)/appliance
APPLIANCE_CPPFLAGS ?=
APPLIANCE_ALL_SRCS = $(APPLIANCE_SRCS) lib/rig/runner.c lib/rig/init.c lib/rig/guest.c
APPLIANCE_OBJS = $(patsubst %.c,$(APPLIANCE_TARGET)/obj/%.o,$(APPLIANCE_ALL_SRCS))

appliance-check:
	@test -n "$(APPLIANCE_SRCS)" || { echo "error: set APPLIANCE_SRCS explicitly"; exit 1; }

$(APPLIANCE_OBJS): | appliance-check

$(eval $(call rig_guest,$(APPLIANCE_TARGET)/init,$(APPLIANCE_TARGET)/obj,$(APPLIANCE_ALL_SRCS),-I$(CURDIR)/include $(APPLIANCE_CPPFLAGS)))
$(APPLIANCE_TARGET)/init: | appliance-check

appliance: $(APPLIANCE_TARGET)/init

selftest-rig:
	$(Q)PYTHONPATH="$(CURDIR)/lib/python" python3 -m unittest discover -s selftest/rig -p 'test_*.py'

lint-rig:
	$(Q)flake8 run run-fuzz run-perf build-kernel lib/python/rig selftest/rig

.PHONY: appliance appliance-check selftest-rig lint-rig

SELFTESTS += selftest-virtio
LINTS += lint-virtio
CLEANS += clean-virtio
HELP_LINES += "virtio: Build the Virtio guest and archive"
HELP_LINES += "virtio-init: Build the Virtio init binary"
HELP_LINES += "virtio-initramfs: Pack the Virtio guest"
HELP_LINES += "virtio-fuzz: Build the Virtio fuzz guest"
HELP_LINES += "virtio-fuzz-initramfs: Pack the Virtio fuzz guest"
HELP_LINES += "virtio-perf: Build the Virtio performance guest"
HELP_LINES += "virtio-perf-initramfs: Pack the Virtio performance guest"
HELP_LINES += "virtio-oracle: Build the x86-64 Linux userspace Virtio oracle runner with VIRTIO_ORACLE_CATEGORIES"
HELP_LINES += "virtio-kernel: Build the Virtio kernel with KERNEL_CONFIGS and KERNEL_ARGS"
HELP_LINES += "selftest-virtio: Run Virtio host tests"
HELP_LINES += "lint-virtio: Lint Virtio Python"
HELP_LINES += "clean-virtio: Remove generated Virtio outputs"
HELP_LINES += "clean-virtio-oracle: Remove generated Virtio oracle runner outputs"

VIRTIO_TARGET = $(TARGET)/virtio
VIRTIO_OBJDIR = $(VIRTIO_TARGET)/obj
VIRTIO_CPPFLAGS = -I include -DRIG_TAG='"vv"'
VIRTIO_SRCS = bin/virtio/init.c lib/virtio/msix_helpers.c \
              lib/virtio/virtio_pci.c lib/virtio/virtio_mmio.c \
              lib/virtio/vring.c lib/virtio/vring_packed.c \
              $(wildcard tests/virtio/*/*.c) $(wildcard tests/virtio/*/fuzz/*.c) \
              lib/rig/pci.c lib/rig/irq.c lib/rig/guest.c lib/rig/platform.c
VIRTIO_FUZZ_SRCS = bin/virtio/fuzz.c lib/virtio/virtio_pci.c \
                   lib/virtio/vring.c lib/rig/pci.c lib/rig/guest.c
VIRTIO_PERF_SRCS = bin/virtio/perf.c lib/virtio/perf_engine.c \
                   lib/virtio/virtio_pci.c lib/virtio/vring.c \
                   lib/virtio/vring_packed.c lib/rig/pci.c lib/rig/guest.c \
                   lib/rig/perf.c lib/rig/clock.c
$(eval $(call rig_guest,$(VIRTIO_TARGET)/init,$(VIRTIO_OBJDIR),$(VIRTIO_SRCS),$(VIRTIO_CPPFLAGS)))
$(eval $(call rig_guest,$(VIRTIO_TARGET)/fuzz,$(VIRTIO_OBJDIR)/fuzz,$(VIRTIO_FUZZ_SRCS),$(VIRTIO_CPPFLAGS)))
$(eval $(call rig_guest,$(VIRTIO_TARGET)/perf,$(VIRTIO_OBJDIR)/perf,$(VIRTIO_PERF_SRCS),$(VIRTIO_CPPFLAGS)))

virtio: virtio-init virtio-initramfs
virtio-init: $(VIRTIO_TARGET)/init
virtio-fuzz: $(VIRTIO_TARGET)/fuzz
virtio-perf: $(VIRTIO_TARGET)/perf
virtio-oracle: $(VIRTIO_TARGET)/oracle

VIRTIO_ORACLE_CATEGORIES ?= vring packed pci mmio state rng console admin
VIRTIO_ORACLE_OBJDIR = $(VIRTIO_OBJDIR)/oracle
VIRTIO_ORACLE_CPPFLAGS = -D_GNU_SOURCE -I bin/virtio/oracle/include \
                         -I bin/virtio/oracle -I include -DRIG_TAG='"vv"'
VIRTIO_ORACLE_WRAPFLAGS = -Wl,--wrap=close,--wrap=usleep,--wrap=virtio_mmio_find,--wrap=virtio_mmio_find_type
VIRTIO_ORACLE_SRCS = bin/virtio/oracle/oracle.c \
                     bin/virtio/oracle/dev_client.c \
                     bin/virtio/oracle/mmio_bridge.c \
                     bin/virtio/oracle/pci_emu.c \
                     bin/virtio/oracle/x86_mmio_decode.c \
                     lib/virtio/msix_helpers.c lib/virtio/virtio_pci.c \
                     lib/virtio/virtio_mmio.c lib/virtio/vring.c \
                     lib/virtio/vring_packed.c lib/rig/platform.c \
                     $(foreach cat,$(VIRTIO_ORACLE_CATEGORIES),$(wildcard tests/virtio/$(cat)/*.c))
VIRTIO_ORACLE_OBJS = $(patsubst %.c,$(VIRTIO_ORACLE_OBJDIR)/%.o,$(VIRTIO_ORACLE_SRCS))

$(VIRTIO_TARGET)/oracle: $(VIRTIO_ORACLE_OBJS)
	@mkdir -p $(dir $@)
	$(Q)$(CC) $(CFLAGS) $(LDFLAGS) $(VIRTIO_ORACLE_WRAPFLAGS) -o $@ $^ -lpthread

$(VIRTIO_ORACLE_OBJDIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(Q)$(CC) $(CFLAGS) -MMD -MP $(VIRTIO_ORACLE_CPPFLAGS) -c -o $@ $<

-include $(patsubst %.c,$(VIRTIO_ORACLE_OBJDIR)/%.d,$(VIRTIO_ORACLE_SRCS))

$(eval $(call rig_archive,virtio-initramfs,$(VIRTIO_TARGET)/init,$(VIRTIO_TARGET)/initramfs.cpio.gz))
$(eval $(call rig_archive,virtio-fuzz-initramfs,$(VIRTIO_TARGET)/fuzz,$(VIRTIO_TARGET)/fuzz-initramfs.cpio.gz))
$(eval $(call rig_archive,virtio-perf-initramfs,$(VIRTIO_TARGET)/perf,$(VIRTIO_TARGET)/perf-initramfs.cpio.gz))

virtio-kernel:
	$(Q)./build-kernel virtio $(foreach config,$(KERNEL_CONFIGS),--config "$(config)") $(KERNEL_ARGS)

selftest-virtio: selftest/virtio/test_lib
	@./selftest/virtio/test_lib
	$(Q)$(PYTHON) -m unittest discover -s selftest/virtio -p 'test_*.py'
	$(Q)$(PYTHON) selftest/virtio/test_run.py
	$(Q)$(PYTHON) selftest/virtio/test_perf.py

selftest/virtio/test_lib: selftest/virtio/test_lib.c $(wildcard include/virtio/*.h) \
                        $(wildcard include/rig/*.h) lib/virtio/perf_engine.c \
                        lib/virtio/vring.c lib/virtio/vring_packed.c lib/rig/perf.c
	$(Q)$(CC) -O2 -Wall -Wextra $(VIRTIO_CPPFLAGS) -o $@ selftest/virtio/test_lib.c \
	  lib/virtio/perf_engine.c lib/virtio/vring.c lib/virtio/vring_packed.c lib/rig/perf.c

lint-virtio:
	$(Q)flake8 lib/python/virtio selftest/virtio tests/virtio

clean-virtio:
	$(Q)$(PYTHON) -m rig.clean "$(VIRTIO_TARGET)" selftest/virtio/test_lib selftest/virtio/cloud-hypervisor

clean-virtio-oracle:
	$(Q)$(PYTHON) -m rig.clean "$(VIRTIO_TARGET)/oracle" "$(VIRTIO_ORACLE_OBJDIR)"

.PHONY: virtio virtio-init virtio-initramfs virtio-fuzz virtio-fuzz-initramfs \
        virtio-perf virtio-perf-initramfs virtio-oracle virtio-kernel \
        selftest-virtio lint-virtio clean-virtio clean-virtio-oracle

SELFTESTS += selftest-mshv
LINTS += lint-mshv
CLEANS += clean-mshv
HELP_LINES += "mshv: Build the MSHV guest and archive"
HELP_LINES += "mshv-init: Build the MSHV init binary"
HELP_LINES += "mshv-initramfs: Pack the MSHV guest"
HELP_LINES += "mshv-kernel: Build the MSHV kernel with MSHV_SOURCE"
HELP_LINES += "mshv-esp: Prepare MSHV boot components"
HELP_LINES += "mshv-firmware: Prepare OpenVMM firmware"
HELP_LINES += "selftest-mshv: Run MSHV host tests"
HELP_LINES += "lint-mshv: Lint MSHV Python"
HELP_LINES += "clean-mshv: Remove generated MSHV outputs"

MSHV_BUILD_GOALS = $(patsubst mshv-%,%,$(filter mshv-init mshv-initramfs,$(MAKECMDGOALS))) \
                   $(if $(filter mshv all,$(MAKECMDGOALS)),initramfs)
MSHV_BUILD_OVERRIDES := $(foreach variable,$(.VARIABLES),$(if $(filter command line,$(origin $(variable))),$(variable)))
export RIG_BUILD_OVERRIDES := $(MSHV_BUILD_OVERRIDES)
ifneq ($(strip $(MSHV_BUILD_OVERRIDES)),)
export $(MSHV_BUILD_OVERRIDES)
endif

mshv mshv-init mshv-initramfs: mshv-build

mshv-build:
	+$(Q)$(PYTHON) -m mshv.build $(or $(strip $(MSHV_BUILD_GOALS)),initramfs)

mshv-kernel:
	$(Q)./build-kernel mshv $(if $(strip $(MSHV_SOURCE)),--source "$(MSHV_SOURCE)") $(KERNEL_ARGS)

mshv-esp:
	$(Q)$(PYTHON) -m mshv.esp --output "$(TARGET)/mshv/mshv-boot-inputs"

mshv-firmware:
	$(Q)$(PYTHON) -m mshv.firmware --output "$(TARGET)/mshv/openvmm-firmware"

selftest-mshv:
	$(Q)$(PYTHON) -m unittest discover -s selftest/mshv -p 'test_*.py'

lint-mshv:
	$(Q)flake8 lib/python/mshv lib/python/hyperv selftest/mshv

clean-mshv:
	$(Q)$(PYTHON) -m rig.clean "$(TARGET)/mshv"

.PHONY: mshv mshv-init mshv-initramfs mshv-build mshv-kernel mshv-esp mshv-firmware \
        selftest-mshv lint-mshv clean-mshv

all: virtio mshv
selftest: $(SELFTESTS)
lint: $(LINTS)
clean: $(CLEANS)
help:
	@printf '%s\n' "all: Build both suites" "selftest: Run all host tests" \
	  "lint: Lint all Python" "clean: Remove generated outputs" \
	  "help: Show targets" $(HELP_LINES)
	@printf '%s\n' \
	  "KERNEL_CONFIGS selects ordered config files. Later files override earlier values." \
	  "KERNEL_ARGS adds builder options. Custom configs require --output DIR." \
	  "RUSTC selects the kernel Rust compiler."
	@printf '%s\n' "MSHV_SOURCE is required for mshv-kernel. TARGET selects the output root." \
	  "MSHV uses Microsoft/configs/x86/mshv_defconfig unless KERNEL_CONFIGS replaces the default config." \
	  "Use --jobs N in KERNEL_ARGS to select kernel parallelism."

.PHONY: all selftest lint clean help
