## What and why

<!-- What does this change, and what problem does it solve? Link the issue if there is one. -->

## How it was tested

<!-- QEMU boards, real hardware (Pi 4), zztest, manual steps. Paste relevant output. -->

## Checklist

- [ ] Builds with no warnings on every preset CI runs (ARMv7-A and AArch64)
- [ ] `smoke` passes
- [ ] `doc-check` is clean: every new function, type and macro has a Doxygen `@brief`
- [ ] Services and drivers use an event loop and don't hold resources they don't need
- [ ] Commit titles follow Conventional Commits with a scope, e.g. `feat(netd): ...`
- [ ] A `zuzu/` submodule bump, if any, points at a commit merged in kagantmr/zuzu
- [ ] Vendored code keeps its license header, and the license is MIT-compatible
- [ ] I reviewed and understand every line, including any LLM-assisted code (see CONTRIBUTING.md)

## Protocol or user-visible changes

<!-- New opcodes, struct layouts, command-line flags or output formats. "None" if none. -->
