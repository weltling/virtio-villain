# Virt Villain

Virt Villain combines the Virtio device tests, the MSHV suite and Rig in one repository. Rig provides shared guest libraries, host orchestration and kernel profiles.

## Entry points

The first argument selects a suite. Entry points work from any directory.

```sh
./run virtio --vmm /usr/bin/qemu-system-x86_64 B0001
./run-fuzz virtio fuzz --vmm /path/to/vmm
./run-perf virtio --vmm /path/to/vmm
./build-kernel mshv --source /path/to/linux
```

Use `--help` before a suite name to list available suites or after it for suite options.

## Build

`make` builds both suites with the system C compiler. `make virtio` and `make mshv` build one suite. Output is in `target/virtio` and `target/mshv`. Set `CC=musl-gcc` to use musl.

`make virtio-fuzz` and `make virtio-perf` build the additional Virtio guests. `make virtio-kernel` and `make mshv-kernel MSHV_SOURCE=/path/to/linux` build guest kernels. `make selftest`, `make lint` and `make clean` apply to all components. `make help` lists the component targets.

## Components

- [Rig](docs/rig/README.md)
- [Virtio](docs/virtio/README.md)
- [MSHV](docs/mshv/README.md)
