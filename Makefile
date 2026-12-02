# SPDX-License-Identifier: Apache-2.0

VV_ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
RIG_DIR ?=
OFFLINE ?=
BOOTSTRAP = RIG_DIR="$(RIG_DIR)" PYTHONPATH="$(VV_ROOT)/lib/python" python3 -m villain
# Resolved once, when the first recipe after deps needs it. Parsing never
# resolves or fetches rig.
RIG_ROOT = $(eval RIG_ROOT := $(shell $(BOOTSTRAP) path))$(RIG_ROOT)
RIG_CPPFLAGS = -I$(RIG_ROOT)/include
# Diagnostic tag shared with the host, villain.TAG.
SUITE_CPPFLAGS = -I include $(RIG_CPPFLAGS) -DRIG_TAG='"vv"'
RIG_PYTHON = PYTHONPATH="$(RIG_ROOT)/lib/python:$(VV_ROOT)/lib/python$(if $(PYTHONPATH),:$(PYTHONPATH))" python3
RECORD_RIG = $(Q)$(RIG_PYTHON) -m rig.revision record "$(TARGET)"

CC      ?= musl-gcc
CFLAGS  ?= -static -O2 -Wall -Wextra -Werror
LDFLAGS ?= -static
STRIP   ?= strip
TARGET  ?= target
OBJDIR  ?= $(TARGET)/obj

# Auto generate per object header dependencies.
DEPFLAGS = -MMD -MP

# Quiet by default; pass V=1 for full command lines.
V ?= 0
Q = $(if $(filter 1,$(V)),,@)

SRCS = bin/init.c \
       lib/msix_helpers.c \
       lib/virtio_pci.c \
       lib/virtio_mmio.c \
       lib/vring.c \
       lib/vring_packed.c \
       $(wildcard tests/*/*.c) \
       $(wildcard tests/*/fuzz/*.c)

# Rig guest library sources, compiled from the resolved Rig checkout.
RIG_LIB_OBJS = $(OBJDIR)/rig/pci.o $(OBJDIR)/rig/irq.o
OBJS = $(patsubst %.c,$(OBJDIR)/%.o,$(SRCS)) $(RIG_LIB_OBJS)
DEPS = $(OBJS:.o=.d)

$(TARGET)/init: $(OBJS)
	@mkdir -p $(TARGET)
	@echo "  LINK  $@"
	$(Q)$(CC) $(CFLAGS) $(LDFLAGS) -I include -o $@ $(OBJS)
	$(RECORD_RIG)

$(OBJDIR)/%.o: %.c
	@mkdir -p $(dir $@)
	@echo "  CC    $<"
	$(Q)$(CC) $(CFLAGS) $(DEPFLAGS) $(SUITE_CPPFLAGS) -c -o $@ $<

-include $(DEPS)

initramfs: $(TARGET)/init
	$(Q)$(RIG_PYTHON) -m rig.initramfs --init "$<" --output "$(TARGET)/initramfs.cpio.gz" --strip "$(STRIP)"
	@echo "$(TARGET)/initramfs.cpio.gz ($$(du -h $(TARGET)/initramfs.cpio.gz | cut -f1))"

deps-check:
	@command -v $(CC) >/dev/null 2>&1 || { echo "error: $(CC) not found. Install musl-tools: apt install musl-tools"; exit 1; }
	@command -v $(STRIP) >/dev/null 2>&1 || { echo "error: $(STRIP) not found. Install binutils: apt install binutils"; exit 1; }
	@command -v python3 >/dev/null 2>&1 || { echo "error: python3 not found. apt install python3"; exit 1; }
	@echo "deps ok: $(CC), strip, python3"
	@if command -v virtiofsd >/dev/null 2>&1 \
	    || [ -x /usr/libexec/virtiofsd ] \
	    || [ -x /usr/lib/virtiofsd ] \
	    || [ -x /usr/lib/qemu/virtiofsd ]; then \
	    echo "optional: virtiofsd found, virtio-fs (F*) tests enabled"; \
	else \
	    echo "optional: virtiofsd not found, virtio-fs (F*) tests will SKIP"; \
	    echo "          install with: apt install virtiofsd"; \
	fi

fuzz-deps-check: deps-check
	@command -v llvm-profdata >/dev/null 2>&1 || { echo "error: llvm-profdata not found. apt install llvm"; exit 1; }
	@command -v llvm-cov >/dev/null 2>&1 || { echo "error: llvm-cov not found. apt install llvm"; exit 1; }
	@echo "fuzz deps ok: llvm-profdata, llvm-cov"

FUZZ_SRCS = bin/fuzz.c \
            lib/virtio_pci.c \
            lib/vring.c

FUZZ_OBJS = $(patsubst %.c,$(OBJDIR)/fuzz/%.o,$(FUZZ_SRCS)) $(OBJDIR)/fuzz/rig/pci.o
FUZZ_DEPS = $(FUZZ_OBJS:.o=.d)

$(TARGET)/fuzz: $(FUZZ_OBJS)
	@mkdir -p $(TARGET)
	@echo "  LINK  $@"
	$(Q)$(CC) $(CFLAGS) $(LDFLAGS) -I include -o $@ $(FUZZ_OBJS)
	$(RECORD_RIG)

$(OBJDIR)/fuzz/%.o: %.c
	@mkdir -p $(dir $@)
	@echo "  CC    $<"
	$(Q)$(CC) $(CFLAGS) $(DEPFLAGS) $(SUITE_CPPFLAGS) -c -o $@ $<

-include $(FUZZ_DEPS)

PERF_SRCS = bin/perf.c \
            lib/perf_engine.c \
            lib/virtio_pci.c \
            lib/vring.c \
            lib/vring_packed.c

PERF_OBJS = $(patsubst %.c,$(OBJDIR)/perf/%.o,$(PERF_SRCS)) $(OBJDIR)/perf/rig/pci.o
PERF_DEPS = $(PERF_OBJS:.o=.d)

$(TARGET)/perf: $(PERF_OBJS)
	@mkdir -p $(TARGET)
	@echo "  LINK  $@"
	$(Q)$(CC) $(CFLAGS) $(LDFLAGS) -I include -o $@ $(PERF_OBJS)
	$(RECORD_RIG)

$(OBJDIR)/perf/%.o: %.c
	@mkdir -p $(dir $@)
	@echo "  CC    $<"
	$(Q)$(CC) $(CFLAGS) $(DEPFLAGS) $(SUITE_CPPFLAGS) -c -o $@ $<

-include $(PERF_DEPS)

fuzz-initramfs: $(TARGET)/fuzz
	$(Q)$(RIG_PYTHON) -m rig.initramfs --init "$<" --output "$(TARGET)/fuzz-initramfs.cpio.gz" --strip "$(STRIP)"
	@echo "$(TARGET)/fuzz-initramfs.cpio.gz ($$(du -h $(TARGET)/fuzz-initramfs.cpio.gz | cut -f1))"

perf-initramfs: $(TARGET)/perf
	$(Q)$(RIG_PYTHON) -m rig.initramfs --init "$<" --output "$(TARGET)/perf-initramfs.cpio.gz" --strip "$(STRIP)"
	@echo "$(TARGET)/perf-initramfs.cpio.gz ($$(du -h $(TARGET)/perf-initramfs.cpio.gz | cut -f1))"

deps:
	@$(BOOTSTRAP) deps $(if $(OFFLINE),--offline)

$(OBJS) $(FUZZ_OBJS) $(PERF_OBJS) selftest/test_lib: | deps

# Rewritten only when the Rig commit, tracked changes or path differ, so
# switching Rig recompiles every object.
RIG_STAMP = $(OBJDIR)/rig-revision.json
$(RIG_STAMP): FORCE | deps
	@mkdir -p $(OBJDIR)
	$(Q)$(RIG_PYTHON) -m rig.revision record "$(OBJDIR)"

$(OBJS) $(FUZZ_OBJS) $(PERF_OBJS): $(RIG_STAMP)

RIG_GUEST_OBJS = $(filter %/rig/pci.o %/rig/irq.o,$(OBJS) $(FUZZ_OBJS) $(PERF_OBJS))
$(RIG_GUEST_OBJS):
	@mkdir -p $(dir $@)
	@echo "  CC    rig/lib/$(notdir $(@:.o=.c))"
	$(Q)$(CC) $(CFLAGS) $(DEPFLAGS) $(SUITE_CPPFLAGS) -c -o $@ $(RIG_ROOT)/lib/$(notdir $(@:.o=.c))

clean:
	@$(BOOTSTRAP) clean "$(TARGET)" "$(OBJDIR)" \
	  selftest/test_lib selftest/cloud-hypervisor

clean-deps:
	@$(BOOTSTRAP) clean-deps

release: deps
	@RIG_DIR="$(RIG_DIR)" $(RIG_PYTHON) -m rig.release "$(VV_ROOT)" "$(TARGET)/release"

selftest: export RIG_DIR := $(RIG_DIR)
selftest: deps selftest/test_lib
	@echo "selftest/lib:"
	@./selftest/test_lib
	@python3 -m unittest discover -s selftest -p 'test_msix_host.py'
	@python3 -m unittest discover -s selftest -p 'test_kernel.py'
	@python3 -m unittest discover -s selftest -p 'test_artifacts.py'
	@python3 -m unittest discover -s selftest -p 'test_runner_modules.py'
	@python3 -m unittest discover -s selftest -p 'test_layout.py'
	@python3 -m unittest discover -s selftest -p 'test_bootstrap.py'
	@echo ""
	@echo "selftest/run:"
	@python3 selftest/test_run.py
	@echo ""
	@echo "selftest/perf:"
	@python3 selftest/test_perf.py

selftest/test_lib: selftest/test_lib.c $(RIG_STAMP) \
		   include/villain/virtio_mmio.h include/villain/virtio_pci.h include/villain/virtio_spec.h \
		   lib/perf_engine.c include/villain/perf_engine.h \
		   lib/vring.c include/villain/vring.h \
		   lib/vring_packed.c include/villain/vring_packed.h \
		   include/villain/virtio_test.h
	$(CC) -O2 -Wall -Wextra $(SUITE_CPPFLAGS) -o $@ selftest/test_lib.c \
	  lib/perf_engine.c lib/vring.c lib/vring_packed.c

PY_SRCS = run run-fuzz run-perf build-kernel $(shell find selftest tests lib -name '*.py' 2>/dev/null)

flake8-deps-check:
	@command -v flake8 >/dev/null 2>&1 || python3 -m flake8 --version >/dev/null 2>&1 || { echo "error: flake8 not found. apt install flake8 or pip install flake8"; exit 1; }

flake8: flake8-deps-check
	@if command -v flake8 >/dev/null 2>&1; then \
	    flake8 $(PY_SRCS); \
	else \
	    python3 -m flake8 $(PY_SRCS); \
	fi

init: $(TARGET)/init
fuzz: $(TARGET)/fuzz
perf: $(TARGET)/perf

KERNEL_CONFIGS ?=
KERNEL_ARGS ?=

guest-kernel: deps
	RIG_DIR="$(RIG_DIR)" ./build-kernel $(foreach config,$(KERNEL_CONFIGS),--config "$(config)") $(KERNEL_ARGS)

help:
	@echo "Targets:"
	@echo "  init                Build the guest init binary at $(TARGET)/init"
	@echo "  initramfs           Pack init into $(TARGET)/initramfs.cpio.gz"
	@echo "  fuzz                Build the fuzz guest at $(TARGET)/fuzz"
	@echo "  fuzz-initramfs      Pack fuzz into $(TARGET)/fuzz-initramfs.cpio.gz"
	@echo "  perf                Build the performance guest at $(TARGET)/perf"
	@echo "  perf-initramfs      Pack perf into $(TARGET)/perf-initramfs.cpio.gz"
	@echo "  selftest            Build and run runner and lib self tests"
	@echo "  guest-kernel        Build an optional Linux image with KERNEL_ARGS"
	@echo "  flake8              Run flake8 across run, run-fuzz, selftest, tests"
	@echo "  deps-check          Verify build dependencies are present"
	@echo "  fuzz-deps-check     Verify fuzz build dependencies are present"
	@echo "  flake8-deps-check   Verify flake8 is present"
	@echo "  deps                Fetch or validate the rig revision pinned in suite.toml"
	@echo "  clean               Remove build outputs"
	@echo "  clean-deps          Remove the managed rig checkouts in .deps"
	@echo "  release             Pack the committed suite with the pinned rig into TARGET/release"
	@echo "  help                Show this message"
	@echo ""
	@echo "Build variables:"
	@echo "  TARGET              Output directory (default: target)"
	@echo "  OBJDIR              Object directory (default: TARGET/obj)"
	@echo "  CC, CFLAGS, LDFLAGS  C compiler and build flags"
	@echo "  STRIP               Guest executable stripping tool"
	@echo "  V=1                 Print compiler commands"
	@echo "  RIG_DIR             Rig checkout to use instead of the pin, relative to this repository"
	@echo "                      Export it so ./run uses the same checkout"
	@echo "  OFFLINE=1           Validate the provisioned rig without fetching"
	@echo "  KERNEL_CONFIGS      Ordered config files or fragments for guest-kernel"
	@echo "                      Later files override earlier values"
	@echo "                      Empty by default, using the bundled kernel profile"
	@echo "  KERNEL_ARGS         Extra build-kernel options, processed after KERNEL_CONFIGS"
	@echo "                      Custom configs require --output DIR"
	@echo "  RUSTC               Optional environment selection for the kernel Rust compiler"
	@echo ""
	@echo "Examples:"
	@echo '  make guest-kernel KERNEL_CONFIGS="/path/base.config /path/extra.config" KERNEL_ARGS="--source /path/linux --output /path/kernel-build"'
	@echo "  ./build-kernel --help lists all kernel source and build options"
	@echo ""
	@echo "clean removes TARGET, custom object outputs and host test binaries."
	@echo "Caches and results inside those output directories are removed too."

include mk/rig.mk

selftest: selftest-rig
lint: flake8

.PHONY: FORCE deps release init fuzz perf initramfs fuzz-initramfs perf-initramfs clean clean-deps selftest flake8 flake8-deps-check help guest-kernel
