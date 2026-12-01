# Contributing

Contributions are welcome. The suite is a static C test executable plus
per family test files. It builds and runs on
[Rig](https://github.com/weltling/rig).

## Adding a Test

1. Pick the family under `tests/`: `ml` for partition lifecycle, `mr` for
   virtual processor registers and state and `tlfs` for Hyper-V behavior
   specified by TLFS. Use the next free numeric ID of that family.
2. Use the existing tests as templates. Each test is a single C file that
   calls `REGISTER_MSHV_TEST(...)` or `REGISTER_MSHV_TEST_XFAIL(...)` at
   the bottom.
3. TL tests record the specification version and numbered section in the
   registration and identify the tested requirement in the comment
   header.
4. Build with `make` and run via `./run <TEST_ID>`.

## Changes

- Run `make selftest` and `make lint`.
- Shared fixtures and ABI definitions live in `lib` and `include/mshv`.
- Changes to shared build or execution behavior belong in Rig. Update the
  Rig pin in `suite.toml` after the Rig change is published.
- Kernel options the suite needs go in `kernel`. Generic options come
  from the Rig base profile and the chunks selected in
  `kernel/manifest.json`.

## Coding Style

- C code builds statically with `-Wall -Wextra -Werror`.
- Keep tests deterministic. No timing dependent assertions.
- Python follows flake8.

## Commit Messages

- One logical change per commit.
- Subject line: `tests: <ID> <short description>` for tests,
  `<area>: <subject>` for everything else. Capital letter after the
  prefix. Hard wrap body at 72 columns.

## Sign-off

All commits must be signed off (`git commit -s`) under the Developer
Certificate of Origin.

## Discussion

Open an issue first for non trivial changes, such as new test families
or changes to shared fixtures.
