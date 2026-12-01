# SPDX-License-Identifier: Apache-2.0

.DEFAULT_GOAL := help

CC ?= gcc
CFLAGS ?= -static -O2 -Wall -Wextra -Werror
LDFLAGS ?= -static
TARGET ?= target
V ?= 0
Q = $(if $(filter 1,$(V)),,@)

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

# Rewritten only when the Rig commit, tracked changes or path differ, so
# switching Rig recompiles every object.
RIG_STAMP = $(APPLIANCE_TARGET)/obj/rig-revision.json
$(RIG_STAMP): FORCE
	@mkdir -p $(dir $@)
	$(Q)PYTHONPATH="$(CURDIR)/lib/python" python3 -m rig.revision record "$(dir $@)"

$(APPLIANCE_OBJS): $(RIG_STAMP)

$(eval $(call rig_guest,$(APPLIANCE_TARGET)/init,$(APPLIANCE_TARGET)/obj,$(APPLIANCE_ALL_SRCS),-I$(CURDIR)/include $(APPLIANCE_CPPFLAGS)))
$(APPLIANCE_TARGET)/init: | appliance-check

appliance: $(APPLIANCE_TARGET)/init

selftest:
	python3 -m unittest discover -s selftest -p 'test_*.py'

lint:
	python3 -m flake8 lib/python selftest

help:
	@echo "Targets:"
	@echo "  selftest            Run shared host tests"
	@echo "  lint                Run Python lint"
	@echo "  help                Show this message"

.PHONY: appliance appliance-check selftest lint help FORCE
