# Versioning

Spes Engine uses `MAJOR.MINOR.PATCH` with a pre-release convention:

- **`0.MINOR.PATCH`**: development progress. Everything before the first release is `0.x.y`.
  - **MINOR** increases when a roadmap step lands (a new module, or a feature the README roadmap lists).
  - **PATCH** increases for fixes and small follow-ups to a step that already landed.
- **`1.0.0` is reserved for the first release.** It is not used for any development milestone.

The version lives in one place: `project(SpesEngine VERSION ...)` in the root `CMakeLists.txt`. The
generated `spes/core/version.h` and the tests are derived from it.

## Commit messages

A version bump commit has the version as its title and a short description of what changed:

```
v0.4.0

Added the RHI and Vulkan backend (device, buffers, textures, shaders, pipelines, command lists),
Slang shader compilation, and GPU tests running on a software driver with validation.

Fixed ...
```

Commits are signed off (`git commit -s`, see `CONTRIBUTING.md`).
