# Contributing

Contributions are welcome. Rig is the shared build and execution library
of Virtio Villain and the MSHV suite. Every change must keep working for
all suites that use it.

## Scope

- Rig holds mechanisms that suites share. Device models, fixtures, test
  policy and suite names stay in the suites.
- A suite supplies its tag and record prefix. Do not add suite strings,
  verdict markers or command line option names to Rig.
- Kernel chunks in `kernel/fragments` hold generic plumbing that any guest
  might need. Options that select what a suite tests belong to the suite
  profile. The base profile in `kernel` holds only what the appliance
  harness needs.
- Add an abstraction when a suite needs it, not for a hypothetical
  consumer.

## Changes

1. Add host tests in `selftest` for new behavior.
2. Run `make selftest` and `make lint`.
3. Validate every suite against the changed checkout. Export `RIG_DIR`
   pointing to it and run the host tests and a representative appliance
   run of each suite.
4. Update the module table in `README.md` when adding a module and
   `docs` when user visible behavior changes.

Suites pin a Rig commit in `suite.toml`. A Rig change reaches a suite only
when the suite updates its pin.

## Coding Style

- C code builds statically with `-Wall -Wextra -Werror`.
- Python follows flake8 with the settings in `.flake8`.
- Keep the suite contract, the result protocol and report formats stable.
  Changing them requires changes in every suite.

## Commit Messages

- One logical change per commit.
- Subject line: `<area>: <subject>`, for example `kernel: Add the vfio
  chunk`. Capital letter after the prefix. Hard wrap body at 72 columns.

## Sign-off

All commits must be signed off (`git commit -s`) under the Developer
Certificate of Origin.

## Discussion

Open an issue first for non trivial changes, such as suite contract
changes, new modules or new kernel chunks.
