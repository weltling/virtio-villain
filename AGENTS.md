# Repository guidance

These rules apply throughout the repository. See [the Rig documentation](docs/rig/README.md) for existing shared interfaces and suite layout.

## Ownership

- Rig owns reusable mechanisms independent of the protocol or device under test. Suites own protocol semantics, device fixtures, wire formats, feature selection, kernel policy and verdict interpretation.
- Keep shared runners VMM agnostic. Use existing Rig launch primitives for portable configuration. Keep test specific launch configuration and host actions in suite sidecars rather than adding test or VMM specific runner options.
- Shared protocol support belongs in a dedicated component rather than Rig. TLFS support must accommodate both KVM and MSHV. Both providers must execute meaningful shared tests. Provider management interfaces and unsupported operations remain explicit.
- Distinguish the hypervisor under test from the outer VMM. Running Hyper-V inside a KVM based VMM tests Hyper-V rather than the KVM TLFS implementation.
- Generic UEFI image construction, firmware preparation and launch mechanisms already belong to Rig. Reuse them. Share Hyper-V loader chains and ESP component policy outside Rig when multiple consumers need them. Do not duplicate generic boot support or move Hyper-V policy into Rig.

## Extraction boundaries

- Search existing Rig interfaces before adding helpers. Prefer adopting an existing mechanism over introducing another abstraction.
- Extract reusable fuzz campaign orchestration without moving suite input formats, mutations, seed policy or protocol specific fault interpretation.
- Extract reusable performance aggregation, comparison mechanics and latency sampling without moving suite report schemas, experiment policy or queue operations.
- Keep generic PCI capability traversal and platform resource discovery separate from protocol specific decoding and device matching. Shared discovery must validate its inputs rather than preserve fixed platform assumptions as a generic contract.
- Use existing Rig process supervision and scoped resource cleanup for auxiliary processes and owned temporary resources. Daemon arguments, device selection and backing file policy remain suite owned.
- Prefer the smallest useful interface. Do not move whole modules merely because they contain some reusable code. Do not create speculative frameworks or abstractions for trivial single use helpers.

## Behavior preservation

- Preserve suite result contracts and expected failure policy. Do not normalize distinct suite semantics during extraction.
- Parse guest verdicts only from stdout. A shared VM batch is complete only after every expected test ID has a complete verdict line. Preserve completed verdicts when the remaining batch times out.
- Keep sidecar failures visible. Do not turn infrastructure failures or unsupported provider operations into successful results.
- Validate moved behavior with focused existing tests and relevant builds. Plain `make -j` must continue to work without compiler overrides.
- Update directly affected documentation when interfaces or usage change. Do not add internal extraction summaries or test status notes to user documentation.

## Validation

- Add tests for new or fixed behavior where possible. A bug fix needs a regression test that fails without the fix.
- Search existing selftests first. Extend an existing test rather than duplicating coverage.
- Run `make selftest` and `make lint` for every change, not only shared code.
- Appliance runs are optional. Run them when the change affects boot, launch, device fixtures or verdict handling and the host supports them. Report which runs were not possible.
