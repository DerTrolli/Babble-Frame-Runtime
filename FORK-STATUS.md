# Fork status, decisions and calibration review

Last updated 2026-12-18 (offline review; nothing was run on a headset for this update). The upstream `.gitignore`
ignores `/docs`, so the fork's status lives in this file.

## State

| Piece | State |
|---|---|
| Gaze calibration (13 dots, per-eye offset or affine, chosen by leave-one-out) | Works on a Frame (device tests 1-3). |
| Eyelid calibration (Relax, Open wide, Close) | Works on a Frame (device tests 1-3). |
| Overlay fix for the countdown flicker (build 7851721, one overlay per screen) | Built; device test 4 not yet run. |
| Upstream sync (weekly workflow, `tools/sync_upstream.sh`) | In place. |
| Look and wording | Not yet in the Trolli Tools style (list below). |

## Decisions

| Date | Decision | Why |
|---|---|---|
| 2026-12-18 | The fork stays GPL-3.0 and a separate repository; Trolli Tools only links to it. | Upstream is GPL-3.0; the rest of Trolli Tools is MIT. See `THIRD-PARTY-NOTICES.md`. |
| 2026-12-18 | Status docs live at the top level (`FORK-STATUS.md`), not in `docs/`. | Upstream ignores `/docs`; an earlier docs commit lost its two files that way. |
| 2026-12-14 | Calibration is optional, off until run, each with its own switch and Reset. | Upstream behaviour is untouched for everyone else. |
| 2026-12-14 | A correction is only used if it predicts held-out dots better than raw gaze. | Never make a good tracker worse. |
| 2026-12-14 | Every overlay picture gets a new file name. | SteamVR caches overlay files by path. |

## Calibration review (Dec 18)

Read against the Trolli Tools style sheet
([STYLE.md](https://github.com/DerTrolli/frame-hand-tests/blob/main/docs/STYLE.md)) and against how other systems
calibrate ([research notes](https://github.com/DerTrolli/frame-hand-tests/blob/main/docs/RESEARCH-calibration-and-panels.md)).

**What is already good.** The flow is short (about 30 s each), cancels by opening the Steam menu, changes nothing on
failure and says so, uses a held-out check, and shows the error in degrees per eye. Tobii's guidance (slow target, a
rest at each point, a shrinking dot) matches what the dots already do.

**To change, in order of value:**

1. **Reset deletes the calibration with no way back.** It replaces the whole setting with `{"enabled": false}`.
   Keep the fitted values and only switch off, or save the previous one as `calibration_previous`.
2. **Sizes and colours are not the style sheet's.** Title 44 px white on 0b0e14, body 26 px b8c0cc, dot ffaa1e,
   Noto Sans. Style sheet: Inter, TEXT 242,243,246, body 38 px, ACCENT ff9933, BG 22,24,30. File:
   `runtime/src/calib/calibration_runner.cpp` (around lines 253-290).
3. **Wording.** Countdown text has long sentences with commas. Style: at most three bullets of about seven words.
   The page row should be called "Eye calibration". "Calibration failed" should be a calm bar with what to do next.
4. **Red Confirm button** on Reset. In Trolli Tools red means recording only; use the accent outline.
5. **No validation pass.** After fitting, show 4-5 new dots and report the measured error with a verdict. Pupil Labs
   advises validating on points that were not used for the fit. Proposed verdicts (our own numbers, no vendor
   publishes a threshold): good under 1.5 degrees, redo above 2.5.
6. **German** strings, English kept as the key, as in the recording app.

**Code notes.** `calibration_session.cpp:107` logs "countdown reset after 0.0 s" always (time is reset before it is
printed). Settings are written with temp file and rename but no `fsync`. Overlay pictures `panel_<pid>_<n>.png`
accumulate during a long session and after a crash. If no sound player is found the tones are silently missing while
the text says "until the double tone".

## Next

1. Device test 4 with the combined update (flicker fix).
2. Items 1-4 above in one change, checked with the x86 harness and rendered pictures before any headset step.
3. Validation pass (item 5), then German.
