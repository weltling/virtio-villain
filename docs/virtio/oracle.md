# Userspace Oracle Runner

`make virtio-oracle` builds an optional host-side runner (`target/virtio/oracle`)
that runs unmodified Virtio suite C tests directly against `lean_virtio_oracle`
from [google/lean-virtio](https://github.com/google/lean-virtio) (or any
compatible oracle implementing the same line protocol) with **no VM boot, no
guest kernel, and no `/dev/kvm`**.

`lean_virtio_oracle` is a standalone binary compiled from a formal,
machine-checked OASIS VIRTIO 1.4 model. It communicates over a line-oriented
`stdin`/`stdout` pipe protocol, allowing `virt-villain` tests to run in
userspace in seconds both to validate formal device models and to cross-check
the tests themselves against strict specification rules.

| Aspect | VMM runner (`./run virtio -m <vmm>`) | Oracle runner (`./target/virtio/oracle`) |
| --- | --- | --- |
| Execution environment | Boots Linux initramfs inside KVM/TCG VM | Native x86-64 Linux userspace process |
| Target under test | VMM binary (`cloud-hypervisor`, QEMU, OpenVMM) | `lean_virtio_oracle` (or compatible pipe oracle) |
| Device register path | Guest MMIO/BAR traps via hypervisor | `PROT_NONE` `mmap` + `SIGSEGV` decoder |
| Host sidecars & VFIO | Supported (QMP/`ch-remote`, VFIO MSI-X) | Not supported (`rig_irq_open` unavailable) |
| Invocation unit | Full suite or filter inside one VM | Single test ID per process (parallelize with `xargs`) |

## Building

`virtio-oracle` is opt-in and does not affect `make`, `make virtio`, or guest
initramfs builds.

```bash
make virtio-oracle        # builds target/virtio/oracle (static x86-64 Linux ELF)
make clean-virtio-oracle  # removes target/virtio/oracle and its object directory
```

By default, `VIRTIO_ORACLE_CATEGORIES` compiles:

```text
vring packed pci mmio state rng console admin
```

Override `VIRTIO_ORACLE_CATEGORIES` on the `make` command line to build a
different subset:

```bash
make virtio-oracle VIRTIO_ORACLE_CATEGORIES="pci mmio"
```

## Usage

Build `lean_virtio_oracle` from
[google/lean-virtio](https://github.com/google/lean-virtio)
(`lake build lean_virtio_oracle`), then pass its path via `--oracle PATH` (which
takes precedence) or `LEAN_VIRTIO_ORACLE`.

### Options

| Option | Effect |
| --- | --- |
| `--list`, `--list-tsv` | Print compiled tests as 6-column TSV (`id`, `desc`, `spec`, `section`, `dev_id`, `flags`). |
| `--oracle PATH` | Path to the oracle binary (overrides `LEAN_VIRTIO_ORACLE`). |
| `--singleport` | Omit `VIRTIO_CONSOLE_F_MULTIPORT` (offered by default on console tests). |
| `--no-emerg` | Omit `VIRTIO_CONSOLE_F_EMERG_WRITE` (offered by default on console tests). |
| `-h`, `--help` | Print CLI usage summary and exit. |

### Examples

```bash
export LEAN_VIRTIO_ORACLE=/path/to/lean-virtio/.lake/build/bin/lean_virtio_oracle

# List compiled tests
./target/virtio/oracle --list

# Run individual tests
./target/virtio/oracle PCI0001
./target/virtio/oracle --oracle "$LEAN_VIRTIO_ORACLE" T0001

# Run negative-feature console tests (without MULTIPORT / EMERG_WRITE)
./target/virtio/oracle --singleport --no-emerg C0028
./target/virtio/oracle --singleport --no-emerg C0031

# Full parallel sweep across all compiled tests (one OS process per test)
./target/virtio/oracle --list | cut -f1 | xargs -P 16 -I{} ./target/virtio/oracle {}
```

Example output:

```text
$ ./target/virtio/oracle PCI0001
[PASS] PCI0001

$ ./target/virtio/oracle T0001
vv-reject include/virtio/virtio_test.h:335: no device response within timeout
[REJECT] T0001
```

### Verdicts and Exit Codes

Each invocation runs one test in an isolated OS process and prints `[<VERDICT>]
<TEST>`:

| Verdict | Meaning |
| --- | --- |
| `PASS` / `REJECT` | Expected outcome: a valid operation completed or malformed input was rejected without wedging. |
| `SKIP` | Precondition not met in userspace (such as kernel VFIO MSI-X, legacy MSI, or SR-IOV). |
| `XFAIL` | Expected failure matched (`TEST_FLAG_XFAIL`). |
| `FAIL` / `WEDGED` / `XPASS` | Mismatch against strict specification rules (or an unexpected pass on an `XFAIL` test). |

Process exit codes:

- `0`: `PASS`, `REJECT`, `SKIP`, `XFAIL`, `--list`, `--list-tsv`, or `-h`/`--help`
- `1`: `FAIL`, `WEDGED`, `XPASS`, or oracle startup / pipe RPC failure
- `2`: Invalid CLI arguments or unknown test ID
- `99`: Unhandled x86-64 MMIO instruction encoding in the `SIGSEGV` decoder

## Limitations

- **x86-64 Linux only**: `x86_mmio_decode.c` decodes x86-64 machine instructions
  from Linux `ucontext_t` and rejects unsupported targets at compile time via
  `#if !defined(__x86_64__) || !defined(__linux__)`.
- **No kernel VFIO or host sidecars**: `rig_irq_open` returns
  `RIG_IRQ_UNAVAILABLE`, so tests gated purely on VFIO MSI-X interrupt
  observation skip cleanly. Tests that depend on external Python host sidecars
  run without host-side actions and may `SKIP`, `FAIL`, or time out depending on
  what each test checks.

## Architecture

```text
  +-----------------------------------+       +-------------------------------+
  | Test thread (unmodified C tests)  |------>| Shared anonymous guest RAM    |
  |  |  volatile BAR4 / MMIO v2 r/w   |       | [0x00010000, 0x20000000)      |
  |  v                                |       | (bin/virtio/oracle/include/   |
  | PROT_NONE mmap + SIGSEGV handler  |       |  rig/util.h, pci_emu.c)       |
  +-----------------------------------+       +-------------------------------+
     |  async-signal-safe SYS_futex RPC                      ^
     v                                                       |
  +-----------------------------------+                      |
  | Worker thread                     |<---------------------+
  | (mmio_bridge.c -> dev_client.c)   |
  +-----------------------------------+
     |  DEV_* line protocol over stdin/stdout pipes
     v
  +-----------------------------------+
  | lean_virtio_oracle (subprocess)   |
  +-----------------------------------+
```

### Why `PROT_NONE` + `SIGSEGV`?

Unmodified Virtio tests read and write device registers through raw `volatile` C
pointers (for example `dev->common->device_status = VIRTIO_STATUS_DRIVER;`).
Inside a VM, those accesses trap to the hypervisor via EPT/NPT. In userspace,
`mmio_bridge.c` allocates `PROT_NONE` anonymous mappings via `mmap(NULL, ...)`
for synthetic PCI BAR4, sibling BAR4, and MMIO v2 register windows, while
`pci_emu.c` exposes matching synthetic BAR/MMIO handles to the test library.
Every register read or write raises `SIGSEGV`; `x86_mmio_decode.c` decodes the
faulting instruction, performs the register transaction, updates `ucontext_t`,
and advances `RIP` without modifying `tests/virtio/` or `lib/virtio/`.

### Why a worker thread + `SYS_futex`?

A `SIGSEGV` handler may only call async-signal-safe functions, whereas speaking
to the oracle subprocess over pipes (`vfprintf`/`getline`), hex-encoding
descriptor payloads, and draining virtqueues uses `stdio` and heap allocation.
When a register fault occurs, the signal handler parks the test thread on a
private `SYS_futex` word and wakes a dedicated worker thread to run the pipe RPC
and drain any kicked queues.

### Components (`bin/virtio/oracle/`)

- `include/rig/util.h` + `pci_emu.c`: replaces guest initramfs
  `/proc/self/pagemap`, `/proc/iomem`, and `MAP_LOCKED` helpers with a shared
  anonymous guest RAM arena at `[0x00010000, 0x20000000)`. Emulates 256-byte
  PCI configuration space (including `VIRTIO_PCI_CAP_PCI_CFG` and MSI-X Message
  Control), a per-process temporary sysfs `vendor`/`device` tree, and
  `rig_irq_*` stubs.
- `x86_mmio_decode.{c,h}`: decodes faulting x86-64 loads, stores, RMW ALU
  operations, `xchg`, `cmovcc`, and bit tests from `ucontext_t` under `-O2`.
- `mmio_bridge.c`: manages `PROT_NONE` mappings, `SIGSEGV` handling, and the
  futex RPC worker lifecycle.
- `dev_client.c`: spawns the oracle subprocess and translates register
  accesses, MSI-X updates, and queue kicks into `DEV_INIT`, `DEV_READ`,
  `DEV_WRITE`, `DEV_QUEUE_INFO`, `DEV_POP_{SPLIT,PACKED}`,
  `DEV_COMPLETE_{SPLIT,PACKED}`, `DEV_SET_MSIX`, `DEV_MSIX_COUNT`, and
  `DEV_FREE`. For `rng` and `console` tests, descriptor bytes cross the pipe as
  hex and device responses are written back to guest RAM; for generic
  `transport` mode tests, `dev_client.c` runs a minimal 1 MiB in-memory block
  payload responder strictly after `DEV_POP_*` succeeds so transport probes
  using `virtio-blk` requests can complete without sending bulk disk payloads
  over the pipe.
- `oracle.c`: CLI argument parsing, TSV listing, and per-test dispatch.
