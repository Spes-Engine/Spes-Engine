# Contributing to Spes Engine

Thanks for your interest in Spes Engine! The project is in early planning, so this document will grow as the codebase does. The rules below are the ones we consider important to fix from day one.

## Ground rules

- Be respectful and constructive. We will adopt the [Contributor Covenant](https://www.contributor-covenant.org/) as our Code of Conduct (`CODE_OF_CONDUCT.md`).
- Open an issue to discuss large changes **before** writing code, so effort is not wasted on a direction we cannot merge.
- Keep pull requests focused: one logical change per PR.

## Licensing and the DCO

Spes Engine is licensed under the **Apache License 2.0**. By contributing, you agree that your contribution is licensed under the same terms.

We use the **Developer Certificate of Origin (DCO)** instead of a contributor license agreement. The DCO is a short statement, in which you certify that you wrote the contribution or otherwise have the right to submit it under the project's license. You can read the full text at <https://developercertificate.org>.

### How to sign off

Add a `Signed-off-by` line to every commit message. Git does this for you with the `-s` flag:

```
git commit -s -m "core: add arena allocator"
```

This produces a line like:

```
Signed-off-by: Your Name <your.email@example.com>
```

The name and email must match your Git configuration, and the name should be your real name or the name you contribute under consistently.

### Forgot to sign off?

- Last commit only: `git commit --amend -s --no-edit`
- Several commits: `git rebase --signoff <base-branch>`, then force-push your branch.

Pull requests with unsigned commits cannot be merged. CI checks this automatically.

### What you must not contribute

- Code you do not have the right to submit (for example code copied from a project with an incompatible license).
- Anything covered by an NDA, including **console SDK code, headers, documentation, or examples**. Console backends live in separate private modules and never appear in this repository.
- Dependencies that are not permissively licensed (see below).

## Versioning and commit titles

- The engine is versioned `0.x.y` until its first release; `1.0.0` is reserved for that release. A landed feature bumps the minor component, a fix bumps the patch component. The canonical version lives in the top-level `CMakeLists.txt` (`project(... VERSION ...)`).
- A commit that lands a version bump is titled with the version alone (for example `v0.2.0`), with the changes listed in the body. Other commits use a short imperative subject (for example `core: add arena allocator`).

## Development workflow

1. Fork the repository and create a branch from `main`.
2. Make your change, with tests and documentation (see the checklist below).
3. Make sure the build, tests, and formatting checks pass locally.
4. Open a pull request describing **what** changed and **why**.
5. Address review feedback. Maintainers may ask for changes before merging.

See the **Building** section of the [README](README.md) for how to configure, build, and test. Local checks that CI also runs: `clang-format` (pinned in `.github/workflows/ci.yml`), `python3 tools/check_layering.py`, and `tools/check_dco.sh <base> <head>`.

## Pull request checklist

- [ ] Every commit is signed off (`git commit -s`)
- [ ] Code is formatted with `clang-format` and passes `clang-tidy`
- [ ] Unit tests are added or updated and pass
- [ ] Public APIs have doc comments
- [ ] Documentation is updated if behavior or APIs changed
- [ ] The change respects the module layering rules (below)
- [ ] No new dependency, or the new dependency is permissively licensed and pinned
- [ ] The change builds on all supported CI configurations

## Architecture rules

1. **Dependencies point downward only**: `core` ← `math` ← `platform` / `rhi` ← `render` / `assets` / `scene` ← `runtime` ← `editor`. CI fails on violations.
2. Each module exposes public headers in `include/<module>/` and keeps implementation in `src/`. Do not include another module's private headers.
3. The RHI interface must not contain backend-specific types.
4. Language bindings depend only on the C API in `engine/capi`, never on C++ headers.

## Dependencies

- Every dependency must have a **permissive license** (Apache-2.0, MIT, BSD, zlib, or similar). No GPL or LGPL code in the engine core.
- Third-party code is **pinned to an exact version** (vendored, or fetched with a hash) so builds are reproducible.
- New dependencies need maintainer approval in the PR discussion. Explain what the dependency does, why it is needed, and what its license is.

## Code style (provisional)

The style may be refined before Milestone 1 begins. Consistency matters more than any individual choice.

- **Language:** C++20. No exceptions and no RTTI in engine code; use a `Result<T>` type for recoverable errors.
- **Naming:**
  - Types and classes: `PascalCase`
  - Functions, methods, and variables: `camelCase`
  - Member variables: `m_` prefix
  - Constants: `kPascalCase`
  - Enum values: `PascalCase`
  - Files: `snake_case.cpp` / `snake_case.h`
  - One namespace per module under the root namespace `spes`
- **C API:** functions use the `spes_` prefix, types use `Spes`, macros use `SPES_`.
- **Memory:** allocate through engine allocators so memory tracking works.
- **Headers:** forward-declare where possible in public headers to keep build times low.

## Tests

- Each module has its own unit tests.
- New features need tests, and bug fixes should add a regression test where practical.
- Renderer changes may additionally require golden-image tests once that infrastructure exists.

## Reporting bugs

Open an issue with:
- What you expected and what happened
- Steps to reproduce
- Platform, compiler, GPU, and driver versions where relevant
- Logs or screenshots if helpful

## Reporting security issues

Please do **not** open a public issue for security vulnerabilities. A private reporting channel (contact address or GitHub security advisories) will be documented in `SECURITY.md`.

## Questions

Use GitHub Discussions once enabled, or open an issue labeled `question`.
