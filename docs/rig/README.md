# Rig

Rig is the shared library for virtualization test appliances in this repository. Suites use it to build appliances, boot them under a VMM, supervise each boot and report results. Device, kernel and boot policy stay in the suite components.

## Suite layout

| Path | Contents |
| --- | --- |
| `run`, `run-fuzz`, `run-perf`, `build-kernel` | Entry points with the suite name first |
| `Makefile` | Shared settings and component build goals |
| `include/NAME` | C headers of the suite |
| `lib/NAME` | C library sources of the suite |
| `lib/python/NAME` | Python package of the suite |
| `lib/python/NAME/suite.py` | Functions for supported entry point modes |
| `bin/NAME` | C programs installed into the appliance |
| `tests/NAME` | Test sources and sidecars |
| `kernel/NAME` | Suite kernel profile and the Rig chunks it selects in `manifest.json` |
| `selftest/NAME` | Host tests of the suite |
| `target/NAME` | Build output, ignored by Git |

C code compiles with `-I include`. The Python path is `lib/python`.

Entry points call `rig.suite.main(mode, argv)`. Rig discovers packages immediately under `lib/python` that contain `suite.py`. Each package defines `TAG` and `PROTOCOL_PREFIX`. Its suite module supplies `run`, `fuzz`, `perf` or `kernel` functions with the signature `mode(context, argv)`. Only suites implementing the requested mode appear in entry point help.

The context provides `root`, `name`, `mode` and `target`. Output defaults to `target/NAME` beneath the repository root. `TARGET` overrides the output root. Entry points do not change the working directory.

## Layout

| Path | Contents |
| --- | --- |
| `include/rig` | Public C headers: result types, diagnostics, test registration, command line options and the guest library |
| `lib/rig` | Shared appliance C sources: PID 1 startup, the test registry runner and the optional guest library |
| `lib/python/rig` | Python library |
| `kernel/rig` | Base kernel profile and optional chunks in `kernel/rig/fragments` |
| `docs/rig` | Detailed documentation |
| `Makefile` | Guest compilation, linking, archive rules, host tests and lint |
| `selftest/rig` | Host tests |

## Host library

The root entry points put `lib/python` first on the import path. `rig.LIBRARY` is its absolute path.

| Module | Interface |
| --- | --- |
| `rig.suite` | Suite discovery and mode dispatch |
| `rig.clean` | Protected cleanup of generated repository paths |
| `rig.appliance` | Launch policy, catalogs, result protocol, supervised execution and reporting |
| `rig.build` | Build descriptions, appliance compilation and recorded kernel results |
| `rig.kernel` | Linux kernel builds from releases, archives, local trees or Git |
| `rig.initramfs` | Reproducible packaging of a static executable as `/init` |
| `rig.vmm` | Portable VMM launch arguments for direct kernel and UEFI firmware boot |
| `rig.boot` | UEFI boot disks, GRUB kernel loading and firmware acquisition |
| `rig.formats` | Checks for bzImage, newc initramfs, UEFI firmware and PE images |
| `rig.process` | Supervised process launch, separate stream capture, deadline watching and termination |
| `rig.supervision` | Guest verdict streams, batch deadlines, terminal control and concurrent host actions |
| `rig.console` | Console following, terminal handling and stream merging |
| `rig.control` | ch-remote, QMP and OpenVMM console commands for running VMs |
| `rig.lifecycle` | Checked pause, resume, snapshot completion, save and restore |
| `rig.execution` | Bounded parallel work submission |
| `rig.campaign` | Fuzz campaign accounting, input evidence storage and worker slot ownership |
| `rig.session` | Test ordering, batching, retries and live result reporting for a run |
| `rig.sidecar` | Discovery, loading and supervision of host actions beside a guest test |
| `rig.reporting` | Result rows, progress, summaries and failure lists |
| `rig.results` | Console verdict parsing, retry folding and JSON and JUnit reports |
| `rig.cache` | Probe results shared between runner processes through shared memory |
| `rig.artifacts` | SHA256 digests, verified atomic downloads and cached GitHub release assets |
| `rig.packages` | Verified package caches, locked extraction and prepared file manifests |
| `rig.coverage` | LLVM tool discovery, coverage collection, counter reduction and corpus selection |
| `rig.elf` | ELF section lookup and bounded section patching |
| `rig.metrics` | Host process and thread accounting, sample statistics and measurement comparison |
| `rig.metadata` | Host metadata, executable versions and file hashes |
| `rig.sockets` | Socket listeners, datagram workers and port allocation |
| `rig.diagnostics` | VMM fault classification and security triage of VMM output |
| `rig.host` | Explicitly requested host tuning for sanitizer instrumented VMMs |
| `rig.images` | Disk image creation, logical capacity and raw disk acknowledgement writes |
| `rig.cli` | Help formatting, memory sizes, test ID matching and glob selection |

Importing a module does not launch a VM, build anything or change the host.
`rig.host` changes host settings only when its functions are called and reverts them on exit.

### Running appliances

Subclass `rig.appliance.Appliance` and pass an instance to
`rig.appliance.main`. It parses the shared options, lists or selects tests,
launches each test in a fresh VM and returns the exit status.

```python
from pathlib import Path
import sys
from rig.appliance import Appliance, main

ROOT = Path(__file__).resolve().parent

class Example(Appliance):
    def add_arguments(self, parser):
        parser.add_argument("--vmm", default="cloud-hypervisor")

    def build_command(self, args, selected, run_id):
        cmdline = (f"console=ttyS0 rdinit=/init "
                   f"ex.run={run_id} ex.tests={','.join(selected)}")
        return [args.vmm, "--kernel", str(args.kernel),
                "--initramfs", str(args.initramfs), "--cmdline", cmdline,
                "--serial", "tty", "--console", "off"]

sys.exit(main(Example("example", "example-v1", ROOT / "build/init",
                      ROOT / "build/initramfs.cpio.gz", tag="ex", protocol_prefix="EX")))
```

Pass absolute paths. The policy supplies the launch command, optional
arguments and the host preflight. Rig owns selection, supervision, protocol
checks and reporting. `kernel` sets a default image and `kernel_build_hint`
explains how to build it. `build_spec` connects the policy to its build
outputs.

`list_tests(binary)` may return the catalog from sources before an executable
exists. `rig.appliance.source_catalog(paths, macro, metadata=True,
definitions=[header])` reads literal registrations with optional
specification version and section fields. Execution always uses the catalog
of the compiled executable.

Each call to `build_command` receives `args.workspace`. This directory is
unique to the test and repetition and is retained with the report.

Preparation that must run inside the appliance deadline belongs in
`execute(argv)`. Return a command from `build_command` that starts a small
consumer launcher. The launcher imports the same policy and calls
`rig.appliance.execute_main(policy)`. `execute` must replace its process with
the VMM. Returning or raising is an infrastructure failure.

### Building appliances

Describe sources and outputs with `rig.build.BuildSpec`. Optional callbacks
prepare generated inputs and build a kernel. `rig.build.main(spec)` performs
the requested actions given on its command line. Pass all goals of one Make
invocation to a single call so they share one build. Command line variables
named in `RIG_BUILD_OVERRIDES` override the build defaults. Appliance
sources are linked with the guest harness in `lib/rig`, and `include` is on
the include path.

Guests with their own entry point can use the `rig_guest` Make macro with the output binary, object directory, source list and preprocessor flags. `rig_archive` takes the archive goal, input binary and output archive.

`target_subdir` selects a component directory beneath the output root. Paths such as the appliance directory and recorded kernel result are resolved beneath it.

`BuildContext.build_kernel` runs `rig.kernel` and records the produced image
in `kernel-result.json` under the output root. Runs use this record unless
`--kernel` overrides it. Nothing is built or downloaded implicitly when tests
run.

### Booting

`rig.vmm.LaunchConfig` selects one of two boot modes. Direct kernel boot sets
`kernel` and usually `initramfs` and `cmdline`. Firmware boot sets `firmware`
and `boot_disk`, a read only raw image that holds the EFI system partition.
`smbios` sets the SMBIOS Type 1 identity. Each backend in `rig.vmm` translates
these settings to its own syntax and rejects settings it cannot express.
`rig.vmm.detect` names the backend implied by an executable name.

`rig.boot.prepare_image` builds a GPT disk with one FAT EFI system partition.
The caller supplies the UEFI bootloader files and Rig adds the kernel, the
initramfs and a GRUB configuration that loads them. Commands such as a
chainloaded hypervisor loader can run before Linux. Images are keyed by the
content of every input, built once and verified before reuse.

The kernel command line is part of the shared image. Per run selection
therefore uses `rig.appliance.smbios_identity` with the
`rig.appliance.smbios_selection_option` guest option. `rig.boot.cloud_hypervisor_firmware` selects Cloud Hypervisor
firmware and `rig.boot.openvmm_firmware` prepares the pinned public OpenVMM
firmware.

`rig.boot.build_image` builds the same disk format in a caller owned directory when the command line varies per boot. Its optional `log` stream captures image tool output. The caller owns cleanup of the output directory.

Hyper-V loader files, GRUB chainload policy and pinned ESP package preparation are provided by `hyperv.boot` and `hyperv.esp`. These platform policies use Rig boot and package mechanisms without depending on a test suite.

### Kernel builds

```sh
PYTHONPATH=lib/python python3 -m rig.kernel --help
```

The builder layers the Rig base profile, the chunks a suite selects and the
suite profile given with `--profile-dir`. Later values override earlier ones,
but nothing may change a base option. `--config` replaces the profile and
`--extra-config` adds fragments last. Requested values are checked strictly.
A base config may be adapted by Kconfig, and each adjustment is reported.
`--cache-dir` and `--build-user` are required. See
[kernel builds](kernel.md) for sources, profiles, offline use and
outputs.

## Guest harness

Include `rig/appliance.h` and register tests in a dedicated linker section.

```c
#include "rig/appliance.h"

struct context {
    int resource;
};

static test_result_t example(struct context *context)
{
    if (context->resource < 0)
        TFAIL("resource: expected a usable descriptor, actual %d", context->resource);
    return TEST_PASS;
}

RIG_REGISTER_TEST(example_registry, EX001, example, "example resource operation");
```

`RIG_REGISTER_TEST_SPEC` adds a specification version and section.
`RIG_REGISTER_TEST_SPEC_XFAIL` marks a known expected failure. An assertion
failure then becomes `XFAIL`. A pass becomes `XPASS` and fails the run.

Every name the guest and host exchange comes from the suite. Rig defines
none. The suite chooses a lowercase tag, for example `ex`, and an uppercase
record prefix, for example `EX`, and passes both to Rig on the guest side and
the host side. Define `RIG_TAG` as the tag string before including
`rig/test.h` when using its diagnostic helpers.

Describe the appliance with `struct rig_appliance` and call
`rig_appliance_main(argc, argv, &appliance)` from `main`. Set the contract
identifier, tag, protocol prefix, registry bounds, context size and an optional
`init_context`. An optional `preflight` returns nonzero when prerequisites
are missing. `cleanup` runs after every test outcome and a cleanup failure
fails the test.

`--list` is safe on the host and prints
`ID<TAB>description<TAB>version<TAB>section`. Test execution requires PID 1.
The appliance mounts procfs, sysfs and devtmpfs and reads `TAG.run=RUN_ID` and
optional `TAG.tests=ID,ID` from `/proc/cmdline`. Diagnostics are printed as
`TAG-infra`, `TAG-spec`, `TAG-kernel`, `TAG-fail` and so on.

For a shared immutable boot image, pass `TAG.config=smbios` instead. Set the
SMBIOS Type 1 serial number to the first 32 characters of the run ID and the
version to `TAG:` followed by the remaining characters. Set the SKU to the
selected IDs separated by `+`. Run IDs may contain letters, digits, `_` and
`-` and must not exceed 63 characters minus the tag length. The encoded selection must not exceed
32 characters. This requires `CONFIG_DMI=y` and `CONFIG_DMIID=y`.

`include/rig/test.h` alone provides the result codes and diagnostic helpers
for guests with their own runner.
`include/rig/cmdline.h` reads `/proc/cmdline` and extracts `key=value`
options for such guests.

### Guest library

Optional helpers for tests that drive devices from the guest. A suite
includes the headers it needs and compiles the listed sources itself.

| Header | Source | Provides |
| --- | --- | --- |
| `rig/util.h` | | Locked page allocation, physical addresses, RAM ranges, `rig_log` and `rig_die` |
| `rig/guest.h` | `lib/rig/guest.c` | PID 1 checks, filesystem mounts and shutdown |
| `rig/catalog.h` | | Registry entries and plain or terminal formatted catalogs |
| `rig/mmio.h` | | MMIO accessors and physical memory mapping |
| `rig/pci.h` | `lib/rig/pci.c` | PCI discovery, rescan, bounded capability iteration, checked config I/O, BAR mapping and MSI-X table and PBA access |
| `rig/platform.h` | `lib/rig/platform.c` | Platform memory resources and device tree compatibility, address cells and bus address translation |
| `rig/io.h` | `lib/rig/io.c` | Checked ioctls, descriptor closure and descriptor flag validation |
| `rig/perf.h` | `lib/rig/perf.c` | Request accounting and performance state |
| `rig/clock.h` | `lib/rig/clock.c` | Elapsed time, timestamp counters, counter calibration and latency sampling |
| `rig/vfio.h` | | The VFIO userspace ABI subset the library uses |
| `rig/irq.h` | `lib/rig/irq.c` | MSI-X observation through VFIO without an IOMMU |

Compile these sources and every source that includes `rig/util.h` with
`-DRIG_TAG='"tag"'`. Log lines and diagnostics carry that tag.

## Result and process contract

With protocol prefix `EX`, the guest emits these records.

```text
EX-BEGIN RUN_ID CONTRACT
EX-RUN RUN_ID EX001
EX-RESULT RUN_ID EX001 PASS
EX-SUMMARY RUN_ID 1 0 0 0
EX-END RUN_ID 0
```

Summary counters are pass, fail, skip and infrastructure. Runs with `XFAIL`
or `XPASS` append xfail and xpass counters. The host checks the run ID,
contract, ordering, selected IDs, verdicts, counters and final status.
Missing, stale, duplicate, malformed or incomplete records are
infrastructure failures.

The launcher must stay attached until the appliance shuts down and relay its
console to stdout. Rig parses records only from stdout. Diagnostics written
to stderr are retained in a separate log. The launcher returns zero for a
completed boot. Test failures come from guest records. A nonzero launcher
exit is an infrastructure failure.

Policies whose guests cannot power off set `host_shutdown=True` and pass
`TAG.shutdown=host`, which `rig.appliance.host_shutdown_option(tag)` returns.
After reporting, the guest emits `TAG-appliance-stop RUN_ID` and waits. Rig validates the results and the stop
marker, then terminates the launcher.

Exit codes are 0 for a pass, 1 for an assertion or cleanup failure and 2 for
infrastructure failures, including timeouts and runs that executed nothing.
The diagnostics directory contains `results.json`, console and stderr logs,
control logs and a workspace for each execution.

## External control

Setting `requires_control=True` makes `--control` mandatory. The executable
is called without a shell.

```text
CONTROL arm --run-id ID --timeout SECONDS
CONTROL recover --run-id ID
CONTROL disarm --run-id ID
```

`arm` must establish a watchdog outside the machine under test and return
zero only after it is active. `recover` must reset or power cycle the test
environment and confirm completion. `disarm` cancels the watchdog. A failed
recovery leaves it armed. Every operation must be idempotent for the run ID
and return nonzero with diagnostics on failure. Parallel jobs require
independent run IDs and simultaneous requests.

Rig also enforces a process deadline and bounded termination. That does not
recover a hung host. Killing the test process is not external recovery.

## Host tests

```sh
make selftest-rig
make lint-rig
```
