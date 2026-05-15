# Contributing to hugifier

Thanks for your interest. The workflow is intentionally lightweight.

## Workflow

- `main` is protected: no direct pushes. All changes land via pull request.
- CI (`.github/workflows/test.yml`) must pass before a PR can be merged.
- Merges are squash-only, which keeps `main`'s history linear and one commit per PR.
- Merged source branches are deleted automatically.

## Setting up

```bash
git clone https://github.com/anadav/hugifier
cd hugifier
./autogen.sh   # regenerates configure via autoreconf
./configure
make
```

`autogen.sh` requires `autoconf`. The runtime build needs the libraries listed under "Dependencies" in the [README](README.md).

## Code style

- `.editorconfig` is the source of truth for indentation and whitespace.
- C, Python, and Shell use 4-space soft tabs. Makefiles use hard tabs. YAML uses 2-space.

## Filing a change

1. Open an issue first if the change is substantial (an architectural change, a new feature, a behavior change). For small fixes and obvious improvements, a PR is fine.
2. Write a focused PR. A clear summary and a short test plan are enough; the PR template is not enforced.
3. Make sure `make` succeeds and `tests/test.py` plus `tests/test_tdispatch_alignment.sh` pass locally if you have an environment where they run.

## Reporting bugs

File an issue with:

- What you ran (commands, environment).
- What you expected.
- What you got, including any error output and the build SHA (`git rev-parse HEAD`).
