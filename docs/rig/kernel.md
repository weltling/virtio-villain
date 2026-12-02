# Linux kernel builds

`rig.kernel` builds Linux images for appliances. It supports the latest
stable Linux release, pinned releases, local checkouts, Git repositories,
HTTP archives and preloaded tarballs. It builds x86_64 and aarch64 images.
Source selection and kernel configuration are independent.

Suites usually wrap the builder in their own command or Make target. The
wrapper supplies the suite profile, the build user and the cache directory
and documents what the suite kernel contains. The builder can also run
directly with Rig on the Python path.

```sh
PYTHONPATH=lib/python python3 -m rig.kernel --help
```

The examples below write `rig-kernel` for
`python3 -m rig.kernel --build-user NAME --cache-dir DIR`.

## Prerequisites

Install the dependencies required by the selected Linux tree. Typical
dependencies are GCC, make, binutils, bc, bison, flex, libelf headers
and OpenSSL headers. Python 3 drives the build. Archive extraction
requires a Python build with `tarfile.data_filter` support. Git sources
need Git. ARM builds on x86_64 need an aarch64 cross compiler.

Only build trusted sources. Kernel makefiles execute commands on the
build machine. No elevated permissions are needed for the builder.

Set `RUSTC` in the environment to select the Rust compiler for
configuration and compilation. When unset, Linux uses its normal compiler
default.

## Profiles

Without `--config` the builder composes the kernel configuration from
profile layers. Later values override earlier ones.

1. The Rig base profile in [kernel](../../kernel/rig). It holds what the
   appliance harness needs to boot from an initramfs, mount proc, sysfs
   and devtmpfs, read SMBIOS through DMI and write to a serial console.
2. Rig chunks that the suite selects. Each chunk in
   [kernel/fragments](../../kernel/rig/fragments) is a reusable set of generic
   options such as `pci`, `vfio` or `hyperv`. `platform` supplies architecture and console support. `userspace` enables process, timer, memory and networking facilities. `memory` enables physical memory access and page inspection. `efi` supplies EFI kernel boot support.
3. The suite profile given with `--profile-dir`.
4. Fragments given with `--extra-config`, in order.

Each layer may contain `common.config` and `ARCH.config`. The base and
suite layers may contain `manifest.json`. Suite manifest entries override
the base. The suite manifest selects chunks with a `fragments` list.

```json
{
  "revision": "s1",
  "fragments": ["pci", "vfio"]
}
```

Chunks and suite configs may add options and change chunk values. They
must not change a base option. The builder refuses such a profile and
names the option, because the appliance would not boot. A chunk holds
only generic plumbing that any guest might need. Options that select what
a suite tests belong to the suite profile.

`--config` replaces all profile layers, the Rig base included. Use it for
a complete custom configuration. `--extra-config` adds fragments after the
profile or after `--config`, for example to change one option for a
single build.

## Latest stable and pinned releases

With no source selector the builder follows the `default` policy of the
merged manifest. `latest-stable` resolves the kernel.org `stable` release
on every invocation. It does not select the separate mainline entry or a
release candidate. The exact version, source URL, archive SHA256 and
release timestamp are recorded with the build.

The manifest also holds an exact pin. Rig provides a fallback pin and a
suite manifest may replace it. Select the pin explicitly for a repeatable
source selection without querying release metadata.

```sh
rig-kernel --pinned --arch x86_64 --jobs 4
rig-kernel --version 7.2.12 --arch x86_64 --jobs 4
```

`--version` selects an exact kernel.org release. Its checksum is
retrieved from the official checksum listing unless supplied with
`--sha256` or covered by the pin. `--pinned` uses the version, checksum
and timestamp from the manifest.

A new kernel release may change Kconfig dependencies. If requested values
cannot be retained, the builder fails rather than silently dropping them.

## Preloaded archives and offline pipelines

A pipeline can preload the source archive and configuration itself. Pass
their paths directly.

```sh
rig-kernel \
  --offline \
  --archive /inputs/linux.tar.xz \
  --config /inputs/kernel.config \
  --sha256 "$EXPECTED_SHA256" \
  --output /work/kernel-build \
  --arch x86_64 --jobs 4
```

The builder reads the supplied files without modifying them. It verifies
the expected checksum before extraction. If `--sha256` is omitted, it
still records the computed archive digest but does not claim independent
checksum verification.

Archives can be uncompressed tar files or compressed with gzip, bzip2 or
xz. They can contain a single top level source directory or the source
files directly. The source root must contain a Linux Makefile.
Extraction rejects paths and links that escape the temporary extraction
directory.

`--offline` prevents builder managed release lookups, Git fetches and
archive downloads. It never falls back to a different source. Missing
archives, configs and checkouts fail explicitly.

Supported offline inputs are a local checkout, a local archive or an
already cached HTTP archive or exact kernel.org release. `--pinned
--offline` checks for `linux-VERSION.tar.xz` in the cache and verifies
it against the manifest. `--version VERSION --sha256 DIGEST --offline`
uses the same cache naming. If the requested version matches the pin,
the checksum argument can be omitted.

Latest stable resolution is unavailable offline because the builder
cannot establish what is currently latest. Git source selection also
fails offline. Use `--source` with a prepared local checkout instead.

Offline mode is not a network sandbox for kernel makefiles, compilers or
other build tools. The pipeline must enforce its no network policy
externally. Any required toolchains, certificates, firmware and other
build dependencies must already be available.

## Local checkout

```sh
rig-kernel \
  --offline \
  --source /path/to/linux \
  --config /path/to/kernel.config \
  --output /path/to/build \
  --arch x86_64 --jobs 4
```

The tree must be prepared for an out of tree Linux build. The builder
does not clean, check out or patch it. Do not modify it while building.
Use a new output directory when changing its revision or toolchain.

## Git repository

```sh
rig-kernel \
  --git-url \
    https://git.kernel.org/pub/scm/linux/kernel/git/stable/linux.git \
  --ref v7.2.12 \
  --config /path/to/kernel.config \
  --output /path/to/build \
  --arch x86_64 --jobs 4
```

Branches, tags and commit IDs are accepted. Each invocation fetches the
requested ref and records the resolved commit. Use a commit ID for
repeatable source selection. A moving branch requires a new output
directory when it resolves to a different commit. Failed fetches do not
fall back to cached revisions.

Cached checkouts must remain unmodified. Git URLs can also identify
local repositories. Authentication uses the normal Git configuration. Do
not embed credentials in URLs. The builder does not initialize
submodules. Use a prepared local checkout if the kernel requires them.

## HTTP or HTTPS archive

```sh
rig-kernel \
  --url https://example.org/linux-custom.tar.gz \
  --sha256 "$EXPECTED_SHA256" \
  --config /path/to/kernel.config \
  --output /path/to/build \
  --arch x86_64 --jobs 4
```

Downloads are cached by URL and reused if present. Use an immutable URL,
an expected checksum or a fresh cache when the remote content changes. A
checksum mismatch fails without replacing the cached artifact.
Interrupted downloads are not installed in the cache.

Without `--sha256`, the builder warns that it is only recording a
computed digest. Build metadata distinguishes an expected checksum
verification from a recorded digest. Official release checksums are
retrieved over HTTPS. The builder does not verify PGP signatures.

## Configuration

Local checkouts, Git sources and custom archives require `--config` or
`--base-config` and an explicit `--output`. Supply a full Linux config or
a fragment. Repeat `--config` to layer fragments in order. The last
explicit value for each option wins.

```sh
rig-kernel \
  --source /path/to/linux \
  --config /path/to/base.config \
  --config /path/to/overrides.config \
  --output /path/to/arm-build \
  --arch aarch64 --cross-compile aarch64-linux-gnu- --jobs 4
```

The builder uses `allnoconfig` with `KCONFIG_ALLCONFIG`. Kconfig
resolves dependencies and disables unspecified options where possible.
Every explicitly requested value is checked against the effective config
before compilation. If an enabled option is unavailable or dependencies
change its value, the build fails with the requested option in the
diagnostic. An absent disabled option is treated as disabled.

Use `--base-config PATH` for a full config from another source revision or
toolchain. Kconfig adapts its values and reports each adjustment with the
requested and effective values. Additional `--config` and `--extra-config`
files override the base and remain strictly checked. Use them to require
essential boot options or features. A base config also requires an
explicit `--output`.

```sh
rig-kernel \
  --source /path/to/linux \
  --base-config /path/to/vendor.config \
  --config /path/to/required.config \
  --output /path/to/vendor-build
```

A complete custom config controls boot prerequisites such as the
initramfs decoder, console and device drivers. The builder adds nothing
to it. It builds kernel images only. It does not build or package
loadable modules, firmware, device trees or bootloaders.

## Outputs and cache

`--cache-dir` holds sources and downloads. Preloaded input archives can
remain on a read only mount. The cache and output directories must be
writable.

Extracted archive trees are keyed by archive content digest. A changed
tarball cannot reuse an older extracted tree. Do not modify cached
source trees.

Release outputs default to `VERSION-REVISION/` under the cache, where
`REVISION` comes from the merged manifest. Bump the suite revision when
its profile changes. An explicit `--output` overrides that location.
Custom sources and custom configs, including `--extra-config`, require
`--output`.

Each output directory contains architecture specific build trees and an
`images/` directory. The x86 images are `vmlinux-x86_64` and
`bzImage-x86_64`. The ARM image is `Image-arm64`. Each build also
exports the effective config, build metadata and SHA256 checksums.

Use `--result PATH` to write a JSON build result after a successful build.
It reports the selected architecture, produced image paths and their SHA256
digests. AMD64 uses the architecture identifier `x86_64`. AArch64 uses
`aarch64`. Consumers can use the reported boot image instead of predicting
an architecture specific filename. Failed builds do not replace the result.

Source preparation and architecture builds use file locks. Changed
source paths, config contents or cross compiler prefixes require a
separate output directory. Local checkouts record their source path but
may contain uncommitted changes and are not claimed to be reproducible.
Archive builds record the content digest. Git builds record the
repository, ref and resolved commit.

Build timestamps default to the Git commit timestamp or the kernel.org
release timestamp when available. Local checkouts, arbitrary archives
and explicit versions without a known release timestamp use epoch zero.
Use `--source-date-epoch SECONDS` to override it. Timestamps alone do
not guarantee identical binaries across different toolchains.

A successful build does not prove the image boots or supports a
particular test. Boot validation must match the selected kernel
configuration and execution environment.

This local build interface adds no CI publishing workflow. When
distributing custom kernels, retain and provide the corresponding
source, configuration and build scripts as required by their licenses.
