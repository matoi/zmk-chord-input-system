# Repository instructions

This file contains repository-wide instructions that are safe to share with
all contributors and development environments.

If `AGENTS.local.md` exists at the repository root, read it after this file.
It may contain ignored, machine-specific paths and validation instructions.

## Understand the specification first

Before reviewing behavior or changing code or documentation, read
`docs/chordis-spec.md` completely and understand the current Chordis
specification. Do not infer the specification solely from prior conversation,
implementation, tests, or explanatory documents.

Document precedence:

1. `docs/chordis-spec.md`: sole normative behavior specification
2. `docs/reference.md` and `docs/reference.en.md`: public API and configuration
3. `docs/design.md`: implementation architecture and rationale
4. `docs/getting-started.md` and `docs/getting-started.en.md`: setup guidance

When implementation, tests, Reference, or Design conflict with the normative
specification, report the conflict. Unless the user explicitly decides to
change the specification, align them with the normative specification.
Behavior changes must update the specification and tests together with the
implementation.

For work involving NICOLA rules, deliberate differences from NICOLA, or
thumb-shift decisions, consult the original NICOLA specification available to
the current environment. Do not confuse an intentional Chordis difference
with an implementation defect.

## Keep validation isolated

Tests, firmware builds, and reproduction environments must not install global
or user-global tools or libraries, or modify host, shell, Git, editor, OS, or
existing development-environment settings.

Use existing project-local toolchains and sources as read-only inputs. Put
task-specific source copies, build trees, generated firmware, caches, and
temporary HOME directories in a dedicated temporary directory and remove them
after validation. Prefer `tests/host/run_isolated.sh` for host tests.

Do not overwrite or patch a managed dependency clone merely to make it consume
the current working tree. Verify which module source a firmware build resolves,
and use the current working tree or a temporary copy through an isolated local
module mechanism.

If a validation command necessarily performs persistent setup, synchronization,
dependency updates, repository updates, or writes outside a task-specific
temporary directory, do not run it. Report the constraint instead.

At the end of validation, confirm that temporary artifacts were removed and
that the repository and any shared build environment have no unintended
changes.

## Embedded stack and memory guardrails

Firmware code targets microcontrollers with small fixed Zephyr thread stacks
(1,024 B default `main` / `SYS_INIT` stack, 2,048 B default `sysworkq` stack).

- Do not place large structs or arrays on the stack (especially in `SYS_INIT`),
  and do not use VLAs, `alloca()`, or dynamic heap allocation (`k_malloc` /
  `malloc`) in `behaviors/*.c`.
- Keep the per-module compiler guardrails in `CMakeLists.txt`
  (`-Werror=stack-usage=256` on GCC, `-Wframe-larger-than=256` on Clang) and
  the non-ASan `-Wframe-larger-than=384` / `-Wvla` / heap checks in
  `tests/host/run_isolated.sh` passing rather than raising limits to hide
  avoidable stack allocations.
