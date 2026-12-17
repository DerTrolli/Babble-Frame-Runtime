# About this fork

This is a personal fork of [Project Babble's Babble Frame Runtime](https://github.com/Project-Babble/Babble-Frame-Runtime)
(GPL-3.0). It adds optional eye calibration, described in [CALIBRATION.md](CALIBRATION.md). Everything else is
upstream's work.

## Staying up to date with upstream

- `main` follows upstream's `main` plus the fork commits. Fork changes stay small and in their own files where they
  can (`runtime/src/calib/`), so upstream merges rarely conflict.
- `tools/sync_upstream.sh` merges the newest upstream `main` into a new `sync/upstream-<date>` branch and pushes it.
  CI then builds both profiles and runs the unit tests on that branch. Merge it into `main` only when CI is green.
- The weekly **Upstream sync** workflow runs the same steps and opens a pull request when upstream has new commits.
  A merge conflict stops the workflow with the conflicting files listed, so nothing half-merged is pushed.

See [docs/STATUS.md](docs/STATUS.md) for the current state and [docs/DECISIONS.md](docs/DECISIONS.md) for why things are the way they are.

## Installing a fork build

Install and roll back with the scripts in the release; the upstream `get.sh` would replace the fork with the upstream
release. `~/.config/babble-frame-runtime/settings.json` is shared: upstream ignores the fork's two extra settings.
