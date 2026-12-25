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
open and the squint is low. With `pupil_gate_relative` (on), both gates follow this eye's own levels over the last
60 s: open means at least 0.72 of its relaxed openness (the 80th percentile, entering again at 0.80 of it), and
squinting means 0.4 above its resting squint (the 20th percentile), so an eye that rests low still gets a live pupil.
Until 3 s of samples exist, an eye counts as open from 0.5. The relaxed level is capped at 1.0, so wide eyes
(openness above 1 is Widen) don't raise the gate. A pupil held for over 10 s is logged (`pupil of view N held`).
Known limit: a squint held for most of a minute becomes the new relaxed level, so after about 48 s the pupil shows
the covered (smaller) size again.

Checked on a Steam Frame on 2026-12-25 (build dev eb461de, with the live request): steady 15 eye frames per second
while worn, no errors and no held-pupil warnings. How the pupils look during a squint is not confirmed yet. The shown size
follows samples that stayed trusted for `pupil_lookback_s` (0.4 s); the last 0.4 s are dropped when the trust ends, so
the start of a squint never reaches the display or the 60 s baseline. After a hold the size returns at 0.3 times the
normal rate for 0.6 s (`pupil_recover_rate`, `pupil_recover_s`). `pupil_gain` is 1.25 instead of 2.0, so a pupil 40%
below the baseline (not 25%) gives the smallest value. The cost is about 0.4 s more delay on real pupil changes.
Setting `pupil_lookback_s` 0, `pupil_squint_gate` 2, `pupil_gate` 0.4, `pupil_gate_hys` 0.1, `pupil_hold_s` 0.1 and
`pupil_gain` 2.0, with `pupil_gate_relative` off, gives upstream's behaviour back. The thresholds are first guesses until measured on a wearer.

## Live eye values for the capture app

The capture socket (protocol 2, unchanged) answers a read-only `{"op":"live"}` after `hello`, which lists
`"features":["live"]`. The reply is `{"op":"live","t_ns":…,"age_ms":…,"left":{…},"right":{…}}`; each eye has `lid`,
`lid_raw`, `widen`, `squint`, `pupil_mm`, `pupil_live` (true while the pupil is live, false while it is held) and
`gaze_yaw_deg`/`gaze_pitch_deg` (right and up positive). A value older than 0.5 s, or one that doesn't exist, is
null; `age_ms` is the age of the newest eye value. "left" and "right" follow the Left/Right output signals (the
wearer's eyes unless `babble_swap` is set). Unknown request fields are ignored. It only reads the expression state:
it changes no settings, no recording and nothing in the eye pipeline. Code: `runtime/src/capture/live_values.*`.

Note for clients: in `hello` and `status`, an eye source's `streaming` is also true while the source is still
Searching (for example while the headset sensor is covered). Check for `state` "Streaming" to know that pictures
really arrive.
