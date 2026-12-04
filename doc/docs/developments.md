
<!--
* SPDX-FileCopyrightText: Copyright 2026 LG Electronics Inc.
* SPDX-License-Identifier: MIT
-->

# TIMPANI Development Guide

This document describes the development workflow, CI/CD pipeline, static
analysis, testing, and best practices for contributing to the TIMPANI project.
The pipeline validates the C/C++ components (`timpani-o`, `sample-apps`), the
`examples/` programs, the `scripts/` folder (C/C++ helper scripts in
`scripts/cpp/` and the Python, shell and YAML files in the rest of `scripts/`),
the documentation (Markdown) and the GitHub workflow files. Coding rules are in
[coding-rule.md](../contribution/coding-rule.md).
`libtrpc/` is no longer used by any component; it stays in the repository but
is not built, tested or linted by the pipeline.

---

## Table of Contents

1. [Development Workflow](#development-workflow)
2. [Branching Strategy](#branching-strategy)
3. [Pull Requests & Code Review](#pull-requests--code-review)
4. [Continuous Integration](#continuous-integration)
5. [Static Analysis](#static-analysis)
6. [Testing](#testing)
7. [Documentation](#documentation)
8. [Rust Code](#rust-code)

---

## Development Workflow

1. Fork the repository and clone your fork.
2. Sync your fork with `develop_1.0` before starting, so that your branch runs
   the current CI pipeline.
3. Create a topic branch for your feature or bugfix.
4. Make your changes, following the [coding rules](../contribution/coding-rule.md).
5. Run the build, tests and static analysis locally (see
   [Running the C/C++ checks locally](#running-the-cc-checks-locally)).
6. Push your branch and open a Pull Request (PR) against the `develop_1.0`
   branch (not `main`).
7. Request a review and address any feedback.
8. Release-qualified changes are promoted from `develop_1.0` to `main` through
   a reviewed release PR.

---

## Branching Strategy

- **main**: Stable, release-qualified code.
- **develop_1.0**: Default branch for ongoing development and integration.
  All developers branch from it and open PRs against it.
- **Topic branches**: Short-lived, one per independent change, named
  `<type>/<issue-number>-<short-description>` (types: `feat`, `fix`,
  `refactor`, `docs`, `test`, `chore`). Delete them after merging.

---

## Pull Requests & Code Review

- All changes must go through a Pull Request (PR).
- PRs must be made against the `develop_1.0` branch, not `main`.
- Link the PR to an issue (`Closes #<issue-number>`).
- Ensure your code passes all CI checks (build, unit tests, formatting, lint).
  A failing build or dependency blocks the merge.
- At least one reviewer must approve before merging.
- Use clear commit messages and describe the validation performed in the PR
  description.

---

## Continuous Integration

The project uses GitHub Actions to build, test and analyze the code on every PR
and on every push to `develop_1.0` and `main`.

The CI checks are:

- build of `timpani-o`, `sample-apps` and `examples/someip` (amd64 and arm64)
- unit tests (GoogleTest, run through CTest)
- AddressSanitizer / UndefinedBehaviorSanitizer test run
- code coverage report (gcovr / lcov)
- clang-format (formatting, changed lines only)
- cppcheck (static analysis)
- markdownlint (documentation, report only)
- actionlint (workflow files)
- Python byte-compile, shell syntax check, YAML parse and pytest for `scripts/`

### CI pipeline layout

`.github/workflows/ci-dispatcher.yml` is the single entry point. It detects
which paths changed and calls only the matching reusable workflow. A manual
run (`workflow_dispatch`) runs everything.

| Changed path | Workflow | What it does |
|:--|:--|:--|
| `timpani-o/` | `run-timpani-o-ci.yml` | build + `ctest` (amd64, arm64), ASan/UBSan, gcovr coverage, image build check |
| `sample-apps/`, `examples/` | `run-native-libs-ci.yml` | CMake build of `sample-apps` and `examples/someip` (amd64, arm64) |
| any C/C++ | `run-cpp-lint.yml` | clang-format (changed lines only), cppcheck |
| `scripts/**` | `run-python-ci.yml` | `compileall` of the Python scripts, `bash -n` of the shell scripts, YAML parse, pytest (`scripts/tests`) |
| `**/*.md` | `run-doc.yml` | markdownlint (report only, uploaded as an artifact) |
| `.github/workflows/` | `run-validate.yml` | actionlint (syntax, job graph, expressions, action inputs, shellcheck) |

`timpani-n` is not part of the pipeline yet; build and test it locally as
described in `timpani-n/README.md` until it is added.

The final `CI Complete Summary` job fails if any triggered job failed or was
cancelled, or if change detection itself failed. Configure it as the required
status check in the branch protection rules of `develop_1.0` and `main` so that
a failing pipeline blocks merging.

Workflow conventions: every job sets `timeout-minutes`, workflows use the least
permissions they need (`contents: read` by default), and action versions are
kept on current majors that run on Node 24. Run `actionlint` locally before
pushing workflow changes:

```bash
docker run --rm -v "$PWD":/repo -w /repo rhysd/actionlint:1.7.12
```

### Scripts layout

| Folder | Content |
|:--|:--|
| `scripts/cpp/` | C/C++ CI scripts used by the timpani-o, native components, lint and package workflows |
| `scripts/rust/` | Rust helper scripts, retained for the Rust code (see [Rust Code](#rust-code)). Not run in CI. |
| `scripts/` (rest) | Python (`mock_pullpiri*.py`, generated protobuf stubs, `tests/`), shell (`*.sh`) and YAML files. Checked by `run-python-ci.yml`. |

### Running the C/C++ checks locally

The workflows call scripts in `scripts/cpp/`, so the same commands work
locally (Ubuntu 22.04 or newer):

```bash
scripts/cpp/installdeps.sh timpani-o lint   # groups: timpani-o, libs, lint, all
scripts/cpp/build.sh timpani-o              # also: sample-apps, examples-someip
scripts/cpp/test.sh timpani-o               # ctest + JUnit XML in dist/tests
scripts/cpp/coverage.sh                     # gcovr reports in dist/coverage/timpani-o
BASE_REF=origin/develop_1.0 scripts/cpp/fmt_check.sh
scripts/cpp/static_check.sh                 # cppcheck
```

The `scripts/` checks (Python, shell, YAML) run the same way locally:

```bash
python3 -m venv .venv && .venv/bin/pip install -r scripts/requirements.txt
.venv/bin/python -m compileall -q scripts
find scripts -name '*.sh' -not -path 'scripts/rust/*' -exec bash -n {} \;
.venv/bin/python -m pytest scripts/tests -v
```

Useful environment variables: `BUILD_TYPE`, `SANITIZE=address,undefined`,
`COVERAGE_MIN_LINES`, `FMT_STRICT=1`, `CPPCHECK_STRICT=1`.

The existing sources are not fully clang-format clean, so the format gate is
incremental: it only fails on lines changed relative to the base branch.

### Release and delivery (CD)

Delivery is tag driven, as in pullpiri. The version comes from the `VERSION`
file (CalVer, see `doc/VERSIONING.md`).

| Tag | Workflow | Result |
|:--|:--|:--|
| `v<VERSION>` (e.g. `v2026.08.0`) | `release.yml` | full CI gates, release packages, GitHub Release, container image |
| `dev*` (e.g. `dev-2026.08.0-1`) | `dev-release.yml` | fast pre-release, no CI gates |

```bash
git tag v2026.08.0
git push origin v2026.08.0
```

`release.yml` steps:

1. CI gates: timpani-o CI, native components CI, C/C++ lint, scripts (Python)
   CI, docs lint and workflow YAML validation.
2. `package` (`run-package.yml`, `scripts/cpp/package.sh`): release build of
   timpani-o for amd64 and arm64 as
   `timpani-o-<VERSION>-linux-<arch>.tar.gz` plus SHA-256 files. It runs in
   parallel with the gates, but its output is only published if every gate
   passed.
3. `publish-release`: only after every gate passed, uploads the packages,
   `SHA256SUMS-timpani`, CI reports, timpani-o coverage report,
   `CHANGELOG.md`, documentation archive and the Eclipse QuEVee quality
   manifest to the GitHub Release.
4. `build-and-push-container` (`build-container.yml`): multi-arch
   (`linux/amd64`, `linux/arm64`) timpani-o image from `timpani-o/Dockerfile`,
   pushed to `ghcr.io/<owner>/timpani26/timpani-o` with the branch, tag and
   commit SHA tags, plus `latest` for `v*` tags.

`dev-release.yml` only runs `package`, publishes the packages and checksums as
a GitHub pre-release and pushes the container image tagged with `dev-latest`.

`timpani-n` packaging is not enabled yet: `scripts/cpp/installdeps.sh` and
`scripts/cpp/build.sh` do not support it.

---

## Static Analysis

### [clang-format](https://clang.llvm.org/docs/ClangFormat.html)

Formatting follows the repository `.clang-format`. The CI gate
(`scripts/cpp/fmt_check.sh`) only checks the lines you changed relative to the
base branch, so untouched code is not flagged. `timpani-o`, `sample-apps` and
`examples` are checked; `libbpf` follows the kernel style (see
`.editorconfig`) and is excluded.

```bash
scripts/cpp/installdeps.sh lint
# check only your changed lines
BASE_REF=origin/develop_1.0 scripts/cpp/fmt_check.sh
# apply formatting to your changed lines
git clang-format --extensions c,cpp,h,hpp origin/develop_1.0
```

Without `BASE_REF` the whole tree is scanned and reported, and the script only
fails when `FMT_STRICT=1`.

### [cppcheck](https://cppcheck.sourceforge.io/)

`scripts/cpp/static_check.sh` analyzes `timpani-o/src`, `sample-apps/src` and
`examples/someip` with `--enable=warning,performance,portability` and the
C++17 standard. The gate fails on findings of severity `error` only; warnings
are listed in the report. Set `CPPCHECK_STRICT=1` to fail on any finding.

```bash
scripts/cpp/static_check.sh
# reports: dist/reports/cppcheck/cppcheck_summary.md, cppcheck_findings.txt
```

### Workflow and documentation lint

- **actionlint** validates every workflow file (see
  [CI pipeline layout](#ci-pipeline-layout)).
- **markdownlint** runs on all `*.md` files. It is report only for now,
  because existing documents contain findings; the report is uploaded as an
  artifact.

---

## Testing

### Unit Tests

Unit tests use [GoogleTest](https://github.com/google/googletest) and are run
through CTest. The `timpani-o` tests are in `timpani-o/tests/`.

```bash
scripts/cpp/installdeps.sh timpani-o
scripts/cpp/build.sh timpani-o
scripts/cpp/test.sh timpani-o     # JUnit XML in dist/tests, summary in dist/reports/test
```

To run the tests with sanitizers, as the CI does:

```bash
SANITIZE=address,undefined BUILD_DIR=dist/build/timpani-o-san \
  scripts/cpp/build.sh timpani-o
BUILD_DIR=dist/build/timpani-o-san scripts/cpp/test.sh timpani-o
```

Add or update focused tests for every new behavior.

### Integration Tests

**TBD.** The integration test procedure and its CI job are not defined yet.
This section is kept as a placeholder for them and will be filled in once the
approach is agreed.

### Code Coverage

Coverage is measured with [gcovr](https://gcovr.com/) (lcov-compatible
output). `scripts/cpp/coverage.sh` builds `timpani-o` with coverage
instrumentation, runs the unit tests and writes HTML, Cobertura XML, LCOV and a
Markdown summary to `dist/coverage/timpani-o`. Only product code under
`timpani-o/src/` is measured.

```bash
scripts/cpp/installdeps.sh timpani-o lint
scripts/cpp/coverage.sh
COVERAGE_MIN_LINES=70 scripts/cpp/coverage.sh   # fail below 70 % line coverage
```

The CI currently reports coverage but does not enforce a minimum:
`COVERAGE_MIN_LINES` defaults to `0`. A minimum will be set once a baseline is
agreed.

---

## Documentation

- Document public interfaces and non-obvious behavior with comments, following
  the [coding rules](../contribution/coding-rule.md).
- Each component has a `README.md` describing its purpose, build and usage.
  Update it when behavior or usage changes.
- Architecture changes belong in `doc/architecture/`; design decisions are
  recorded as DDRs in `doc/design/`.
- Update the project documentation when adding new features or modules.

---

## Rust Code

The Rust implementation (`timpani_rust/`) and its helper scripts
(`scripts/rust/`) are kept in the repository for backward compatibility with
the related folders, but Rust is not in scope for the
`develop_1.0` pipeline. No workflow calls the Rust scripts, so none of the Rust tools (rustfmt, clippy, cargo audit,
cargo deny, cargo tarpaulin) is required to contribute to the C/C++ components.

If Rust development is resumed, see `timpani_rust/README.md` and the scripts in
`scripts/rust/`, and re-enable a Rust CI workflow in the dispatcher.
