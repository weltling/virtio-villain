# Contributing

## Shared rules

Keep tests deterministic. Avoid timing dependent assertions. C code builds statically with `-Wall -Wextra -Werror`. Python follows `.flake8`. Run `make selftest` and `make lint` for changes to shared behavior.

Use one logical change per commit. Subjects use `<area>: <Subject>` with a capital letter after the prefix. Test subjects use `tests: <ID> <Short description>`. Wrap commit bodies at 72 columns. All commits require sign off with `git commit -s` under the Developer Certificate of Origin.

Open an issue first for non trivial changes such as new device support, shared APIs or test families.

## Rig

Rig holds shared mechanisms. Device models, fixtures, test policy and suite names stay in the suites. Each suite supplies its tag and record prefix. Keep the result protocol and report formats stable.

The base profile in `kernel/rig` holds appliance plumbing. Generic optional features belong in `kernel/rig/fragments`. Options selecting what a suite tests belong in the suite profile. Add abstractions for actual suite needs rather than hypothetical consumers.

Add host tests in `selftest/rig` for new behavior. Validate affected suites with their host tests and representative appliance runs where supported. Update the module table in [the Rig README](docs/rig/README.md) when adding modules and update user documentation for visible changes.

## Virtio

### Adding a test

1. Select the device under `tests/virtio/<device>/` and the next free numeric ID.
2. Use an existing single C file as a template with `REGISTER_TEST(...)` at the bottom.
3. Reference the specification section in the header comment and registration.
4. Build with `make virtio` and run with `./run virtio -m <vmm> <TEST_ID>`.

For host actions such as hot plug, snapshot or pause, add a Python sidecar beside the C file with the same numeric ID. For example use `tests/virtio/blk/b0200_*.c` and `tests/virtio/blk/b0200_*.py`. The runner discovers it and runs `run(ctx)` in a background thread.

Packed tests use `REGISTER_TEST_PACKED`. Use `REGISTER_TEST_PACKED_Q` to select an explicit queue, such as RX queue 0 for network tests.

The context provides `backend.name`, `vmm_pid`, `tmpdir`, `api_sock`, `disk`, `log()`, `wait_text(pattern, timeout)`, `stop_event` and `vm_api(command, args)`. The last helper uses `ch-remote` for Cloud Hypervisor and QMP for QEMU. Skip when the backend is unsupported or `api_sock` is `None`. The guest reports SKIP if the host action did not happen and FAIL only when the host acted and the device violated the specification. See [Host side sidecars](docs/virtio/README.md#host-side-sidecars).

### Adding a device

1. Add the device ID in `include/virtio/virtio_pci.h`.
2. Add device helpers in `lib/virtio` and `include/virtio` only when generic transport helpers do not suffice.
3. Create `tests/virtio/<device>/` with a unique test ID prefix.
4. Update discovery in `bin/virtio/init.c` if needed.
5. Update the coverage table in [the Virtio README](docs/virtio/README.md).

Use C89 with selected C99 features. Harness paths use the fixed page pool through `rig_alloc_pages` rather than dynamic allocation. Keep functions static unless they belong to the library API.

## MSHV

### Adding a test

1. Select the family in `tests/mshv`: `ml` for partition lifecycle, `mr` for virtual processor registers and state or `tlfs` for Hyper-V behavior. Use the next free numeric ID.
2. Use an existing single C file with `REGISTER_MSHV_TEST(...)` or `REGISTER_MSHV_TEST_XFAIL(...)` at the bottom.
3. TL tests record the specification version and numbered section in the registration and identify the requirement in the header comment.
4. Build with `make mshv` and run with `./run mshv <TEST_ID>`.

Shared fixtures and ABI definitions live in `lib/mshv` and `include/mshv`. Shared build or execution mechanisms belong in Rig. Suite kernel options belong in `kernel/mshv`. Generic options come from `kernel/rig` and the chunks selected by `kernel/mshv/manifest.json`.
