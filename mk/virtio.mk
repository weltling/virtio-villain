# SPDX-License-Identifier: Apache-2.0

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
HELP_LINES += "virtio-kernel: Build the Virtio kernel with KERNEL_CONFIGS and KERNEL_ARGS"
HELP_LINES += "selftest-virtio: Run Virtio host tests"
HELP_LINES += "lint-virtio: Lint Virtio Python"
HELP_LINES += "clean-virtio: Remove generated Virtio outputs"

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

.PHONY: virtio virtio-init virtio-initramfs virtio-fuzz virtio-fuzz-initramfs \
        virtio-perf virtio-perf-initramfs virtio-kernel selftest-virtio lint-virtio clean-virtio
