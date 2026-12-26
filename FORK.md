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
The `fork-dev` prerelease holds one chosen build: CI publishes it only from a manual run (Actions > CI > Run workflow
on the branch), so new commits never replace the build that is installed on a headset.

## Pupil squint guard

A squint or a closing lid covers part of the pupil, so the eye kit reads it smaller, and upstream sent the smallest
dilation (the pupils snapped to tiny in VRChat). The fork's pupil tracker shows a pupil only while it can be trusted,
and otherwise holds the last trusted size.

- **Lid:** with `pupil_gate_relative` (on) the gate follows this eye's relaxed openness (the 80th percentile of the
  last 60 s, capped at 1.0 so wide eyes don't raise it): trusted from 0.90 of it, held below 0.82 (`pupil_gate`,
  `pupil_gate_hys`). Until 3 s of samples exist, an eye counts as open from 0.5.
- **Squint:** held when the squint is 0.4 above its resting level (the 20th percentile). With `pupil_squint_both` (on)
  the guard uses the average of both eyes' squint, because a squint on one side covers the other pupil too while
  that eye's own squint value can stay low. The squint sent to VRChat is unchanged.
- **Gaze:** the pupil of an eye that looks far outward, or down, is hidden or covered in the camera picture while its
  lid and squint look normal. Relative to the eye's own centre, the pupil is held when the eye looks outward more than
  16 degrees (`pupil_gaze_out_deg`), down more than 30 with less than 10 sideways (`pupil_gaze_down_deg`,
  `pupil_gaze_down_max_yaw`), or outward more than 9 and down more than 20 (`pupil_gaze_out_down_yaw`,
  `pupil_gaze_out_down_deg`); it is released 2 degrees inside the gates (`pupil_gaze_hys_deg`). The gaze comes from
  the gaze pipeline; without a fresh gaze, or before 5 s of centre samples, the gaze gates are off. 0 turns a gate off.
  The centre's yaw is the median of the eye's gaze over `pupil_gaze_centre_s` (60 s) while open and not squinting, at
  most 12 degrees off straight ahead. Its pitch is SteamVR's straight ahead (`pupil_gaze_pitch_centre_max_deg` 0):
  in the recordings the wearer looked down for long stretches, which pulled a learned pitch centre 8 to 12 degrees
  down, so the down gate missed most covered pupils (35 of 48 eye-holds caught instead of 44).
- **Hold and return:** the shown size follows samples that stayed trusted for `pupil_lookback_s` (0.4 s); the last
  0.4 s are dropped when the trust ends, so the start of a squint never reaches the display or the 60 s baseline.
  After a hold the size returns at 0.3 times the normal rate for 0.6 s (`pupil_recover_rate`, `pupil_recover_s`).
  `pupil_gain` is 1.25 instead of 2.0, so a pupil 40% below the baseline (not 25%) gives the smallest value. The cost
  is about 0.4 s more delay on real pupil changes. A pupil held for over 10 s is logged (`pupil of view N held`).

The gate values are provisional (one wearer, one evening). Replayed with the openness the runtime really saw (the
calibrated, filtered lid stored in the recordings) instead of the raw lid, lid gate 0.82 gave 16.7/16.2/24.8% wrong
frames (raw lid: 20.0/18.7/23.0%); gates from 0.72 to 0.90 differ by about as much as the three wears do, so 0.82
stays. Replayed with SteamVR's gaze on every frame, the learned yaw centre stayed within 7.4 degrees of the centre
measured on the dots (median 1 to 3), and the gaze gates caught the same 44 of 48 covered eye-holds with 4 false
holds as with the measured centre, with a down gate of 25 degrees. That gate held the pupil in 14 to 25% of the
frames, so 120 eye pictures looking down were judged without knowing the angle: between 20 and 30 degrees down the
pupil was about 70% visible (lashes over its top), below 30 degrees about 40%. Against the same eye looking ahead
within 5 s, the raw pupil read 0 to 6% small between 25 and 30 degrees down and 20 to 24% small below 30 in two of
the three wears (in the third it read 16 to 19% small from 20 degrees down already, which no pitch gate fixes). So
the down gate is 30 degrees; it catches 38 of 48 covered eye-holds with 1 false hold, and misses the straight-down
dot (about 25 to 29 degrees) in the right eye, where the raw pupil read normal in 4 of 6 holds.

Known limits: a squint held for most of a minute becomes the new relaxed level, so the pupil then shows the covered
size again; the gaze centre assumes the wearer mostly looks ahead. The thresholds come from one wearer's recordings
(three wears, one evening), replayed through this code: against a stand-in truth, the share of non-calm frames with
a wrong pupil fell from 26.5-27.3% (lid gate 0.72, own squint) to 18.7-23.0%, with calm frames held at about the same
rate (13-15%); the gaze gates caught 44 of 48 hidden or covered eye-holds with 4 false holds of 108 visible ones.
Setting `pupil_lookback_s` 0, `pupil_squint_gate` 2, `pupil_gate` 0.4, `pupil_gate_hys` 0.1, `pupil_hold_s` 0.1,
`pupil_gain` 2.0, the gaze gates 0 and `pupil_gate_relative` and `pupil_squint_both` off gives upstream's behaviour.

Checked on a Steam Frame on 2026-12-25 (build dev eb461de, before the averaged squint, lid gate 0.82 and gaze gates):
steady 15 eye frames per second while worn, no errors and no held-pupil warnings.

## Live eye values for the capture app

The capture socket (protocol 2, unchanged) answers a read-only `{"op":"live"}` after `hello`, which lists
`"features":["live"]`. The reply is `{"op":"live","t_ns":…,"age_ms":…,"left":{…},"right":{…}}`; each eye has `lid`,
`lid_raw`, `widen`, `squint`, `pupil_mm` (shown), `pupil_live` (true while the pupil is live, false while it is held),
`pupil_raw_mm` (the eye kit's value before the guard), `squint_own` (this eye's squint before averaging) and
`gaze_yaw_deg`/`gaze_pitch_deg` (right and up positive). A value older than 0.5 s, or one that doesn't exist, is
null; `age_ms` is the age of the newest eye value. "left" and "right" follow the Left/Right output signals (the
wearer's eyes unless `babble_swap` is set). Unknown request fields are ignored. It only reads the expression state:
it changes no settings, no recording and nothing in the eye pipeline. Code: `runtime/src/capture/live_values.*`.

Note for clients: in `hello` and `status`, an eye source's `streaming` is also true while the source is still
Searching (for example while the headset sensor is covered). Check for `state` "Streaming" to know that pictures
really arrive.
