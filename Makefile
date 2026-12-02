# SPDX-License-Identifier: Apache-2.0

.DEFAULT_GOAL := all
TARGET ?= target
CC = musl-gcc
CFLAGS ?= -static -O2 -Wall -Wextra -Werror
LDFLAGS ?= -static
STRIP ?= strip
V ?= 0
Q = $(if $(filter 1,$(V)),,@)
PYTHON_PATH = lib/python
PYTHON = PYTHONPATH="$(CURDIR)/$(PYTHON_PATH)" python3
KERNEL_CONFIGS ?=
KERNEL_ARGS ?=

include mk/rig.mk mk/virtio.mk

all: virtio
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

.PHONY: all selftest lint clean help
