# SPDX-License-Identifier: Apache-2.0
TARGET ?= target
SUITE_ROOT := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
RIG_DIR ?=
OFFLINE ?=
KERNEL_CONFIGS ?=
KERNEL_ARGS ?=

.DEFAULT_GOAL := initramfs

BOOTSTRAP = RIG_DIR="$(RIG_DIR)" PYTHONPATH="$(SUITE_ROOT)/lib/python" python3 -m mshv
# Expanded by recipes after deps has run. Parsing never resolves or fetches rig.
RIG_ROOT = $(shell $(BOOTSTRAP) path)
RIG_PYTHON = PYTHONPATH="$(RIG_ROOT)/lib/python:$(SUITE_ROOT)/lib/python$(if $(PYTHONPATH),:$(PYTHONPATH))" python3
RIG_BUILD_GOALS = $(filter init initramfs kernel,$(MAKECMDGOALS)) \
  $(if $(filter mshv mshv-initramfs,$(MAKECMDGOALS)),initramfs)
RIG_BUILD_OVERRIDES := $(foreach variable,$(.VARIABLES),$(if $(filter command line,$(origin $(variable))),$(variable)))
export RIG_BUILD_OVERRIDES
ifneq ($(strip $(RIG_BUILD_OVERRIDES)),)
export $(RIG_BUILD_OVERRIDES)
endif

deps:
	@$(BOOTSTRAP) deps $(if $(OFFLINE),--offline)

init initramfs kernel mshv mshv-initramfs: rig-build

rig-build: deps
	+@cd "$(SUITE_ROOT)" && $(RIG_PYTHON) -m mshv.build $(or $(strip $(RIG_BUILD_GOALS)),initramfs)

esp: deps
	cd "$(SUITE_ROOT)" && $(RIG_PYTHON) -m mshv.esp --output "$(TARGET)/mshv-boot-inputs"

openvmm-firmware: deps
	cd "$(SUITE_ROOT)" && $(RIG_PYTHON) -m mshv.firmware --output "$(TARGET)/openvmm-firmware"

clean:
	@$(BOOTSTRAP) clean "$(TARGET)"

clean-deps:
	@$(BOOTSTRAP) clean-deps

release: deps
	@RIG_DIR="$(RIG_DIR)" $(RIG_PYTHON) -m rig.release "$(SUITE_ROOT)" "$(TARGET)/release"

selftest: deps
	python3 -m unittest discover -s selftest -p 'test_*.py'

lint:
	python3 -m flake8 run lib/python selftest

help:
	@echo "Targets:"
	@echo "  init                Build the MSHV test executable"
	@echo "  initramfs           Build and package the executable as /init (default)"
	@echo "  mshv, mshv-initramfs Aliases for initramfs"
	@echo "  kernel              Build the selected Linux source offline"
	@echo "  esp                 Download and extract pinned boot component RPMs"
	@echo "  openvmm-firmware    Download and extract pinned public MSVM firmware"
	@echo "  selftest            Run host tests without booting an appliance"
	@echo "  lint                Run Python lint"
	@echo "  deps                Fetch or validate the rig revision pinned in suite.toml"
	@echo "  clean               Remove the entire selected output directory"
	@echo "  clean-deps          Remove the managed rig checkouts in .deps"
	@echo "  release             Pack the committed suite with the pinned rig into TARGET/release"
	@echo "  help                Show this message"
	@echo ""
	@echo "Build variables:"
	@echo "  RIG_DIR             Rig checkout to use instead of the pin, relative to this suite"
	@echo "                      Export it so ./run uses the same checkout"
	@echo "  OFFLINE=1           Validate the provisioned rig without fetching"
	@echo "  MSHV_SOURCE         Required kernel source directory (current: $(or $(MSHV_SOURCE),not set))"
	@echo "  TARGET              Output directory (default: target)"
	@echo "  CC, CFLAGS, LDFLAGS  C compiler and build flags"
	@echo "  V=1                 Print compiler commands in appliance and kernel builds"
	@echo "  KERNEL_CONFIGS      Optional ordered config files or fragments"
	@echo "                      Default: MSHV_SOURCE/Microsoft/configs/x86/mshv_defconfig"
	@echo "                      Kconfig adjustments to the default are reported"
	@echo "                      Required appliance options remain strict"
	@echo "                      A nonempty list replaces the default config"
	@echo "                      Explicit custom configs are checked strictly"
	@echo "                      Later files override earlier values"
	@echo "  KERNEL_ARGS         Extra build-kernel options, processed after KERNEL_CONFIGS"
	@echo "                      Use --output DIR for a different config or toolchain"
	@echo "                      Use --jobs N to override the CPU count"
	@echo "  RUSTC               Kernel Rust compiler (default: false for C configurations)"
	@echo "                      Set RUSTC=rustc for a compatible custom Rust config"
	@echo ""
	@echo "Examples:"
	@echo '  make -j init initramfs'
	@echo '  make -j init initramfs kernel esp openvmm-firmware MSHV_SOURCE=/path/to/linux'
	@echo '  make esp'
	@echo '  make openvmm-firmware'
	@echo '  make kernel MSHV_SOURCE=/path/linux'
	@echo '  make kernel MSHV_SOURCE=/path/linux KERNEL_CONFIGS="/path/base.config /path/extra.config" KERNEL_ARGS="--output /path/custom-kernel"'
	@echo '  PYTHONPATH="$$(PYTHONPATH=lib/python python3 -m mshv path)/lib/python" python3 -m rig.kernel --help'
	@echo '                      lists all kernel build options'
	@echo ""
	@echo "Relative paths are resolved from this suite directory."
	@echo "clean also removes cached boot components, kernel caches and saved results in TARGET."
	@echo "Runs use TARGET/mshv-boot-inputs/esp without downloading boot components."
	@echo "Use ./run --esp PATH to select another boot component directory."
	@echo "Use ./run --help for execution options."

.PHONY: deps release rig-build init initramfs mshv mshv-initramfs kernel esp openvmm-firmware clean clean-deps \
	selftest lint help
