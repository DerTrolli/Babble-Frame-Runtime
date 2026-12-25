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

## Installing a fork build

Install and roll back with the scripts in the release; the upstream `get.sh` would replace the fork with the upstream
release. `~/.config/babble-frame-runtime/settings.json` is shared: upstream ignores the fork's two extra settings.

## Pupil squint guard

A squint or a closing lid covers part of the pupil, so the eye kit reads it smaller, and upstream sent the smallest
dilation (the pupils snapped to tiny in VRChat). The fork's pupil tracker trusts a pupil only while the eye is clearly
open (`pupil_gate` 0.72 with `pupil_gate_hys` 0.08) and the squint is low (`pupil_squint_gate` 0.4). The shown size
follows samples that stayed trusted for `pupil_lookback_s` (0.4 s); the last 0.4 s are dropped when the trust ends, so
the start of a squint never reaches the display or the 60 s baseline. After a hold the size returns at 0.3 times the
normal rate for 0.6 s (`pupil_recover_rate`, `pupil_recover_s`). `pupil_gain` is 1.25 instead of 2.0, so a pupil 40%
below the baseline (not 25%) gives the smallest value. The cost is about 0.4 s more delay on real pupil changes.
Setting `pupil_lookback_s` 0, `pupil_squint_gate` 2, `pupil_gate` 0.4, `pupil_gate_hys` 0.1, `pupil_hold_s` 0.1 and
`pupil_gain` 2.0 gives upstream's behaviour back. The thresholds are first guesses until measured on a wearer.
