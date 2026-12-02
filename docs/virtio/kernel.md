# Optional Linux builds

Run [build-kernel](../../build-kernel) with `virtio` as the first argument to build a Linux image with the Virtio profile. Use `./build-kernel virtio --help` to list its options. The `virtio-kernel` Make target forwards `KERNEL_CONFIGS` and `KERNEL_ARGS` to the same command.

`build-kernel` runs the Rig kernel builder with this suite profile, the
build user `virt-villain` and the cache `target/virtio/guest-kernel/`. Source
selection, prerequisites, offline use, configuration checks and outputs
are described in the Rig
[kernel build documentation](../rig/kernel.md).

Normal appliance builds do not build a kernel. The runner continues to
download its existing default kernel. Select a custom image explicitly
with `--kernel`.

## Profile

The profile in [kernel](../../kernel/virtio) is layered on the Rig base profile,
which provides what the appliance harness needs to boot.

- [manifest.json](../../kernel/virtio/manifest.json) selects the Rig `pci` and
  `vfio` chunks and holds the release policy and pin. Without a source
  selector the builder resolves the latest kernel.org stable release.
  `--pinned` selects the exact pinned release.
- [common.config](../../kernel/virtio/common.config) and the architecture configs
  enable builtin virtio transports and drivers, SCSI, vsock, 9P, FUSE,
  virtio-fs, input and the serial and PCI options the tests use.

The profile revision is part of the default output directory
`target/virtio/guest-kernel/VERSION-REVISION/` and of the kernel local version.

The profile includes ACPI PCI hotplug support. Custom kernels for these
tests need `CONFIG_ACPI`, `CONFIG_HOTPLUG_PCI` and
`CONFIG_HOTPLUG_PCI_ACPI` enabled. On aarch64 they also need
`CONFIG_EFI`. The runner enables ACPI by default when launching Cloud
Hypervisor PCI tests on aarch64.

```sh
make virtio-kernel KERNEL_ARGS="--arch x86_64 --jobs 4"
./build-kernel virtio --pinned --arch x86_64 --jobs 4
```

## Custom configs

`KERNEL_CONFIGS` is a space separated list of config files and fragments.
Later files override earlier values. A nonempty list replaces the whole
profile including the Rig base. To change single options on top of the
profile, pass `--extra-config` in `KERNEL_ARGS`. Custom configs require an
explicit output directory.

```sh
make virtio-kernel \
  KERNEL_CONFIGS="/path/base.config /path/extra.config" \
  KERNEL_ARGS="--source /path/linux --output /path/kernel-build --offline"
./build-kernel virtio --extra-config /path/one-option.config \
  --output /path/kernel-build --arch x86_64 --jobs 4
```

Use `make help` for Make variables and `./build-kernel virtio --help` for all
source and build options.

## Running with a built kernel

```sh
make virtio-initramfs
./run virtio -m /path/to/cloud-hypervisor \
  --kernel /path/to/build/images/vmlinux-x86_64 PCI0127
./run virtio -m /path/to/qemu-system-x86_64 \
  --kernel /path/to/build/images/bzImage-x86_64 PCI0127
```

A successful build does not prove the image boots or supports a
particular test.
