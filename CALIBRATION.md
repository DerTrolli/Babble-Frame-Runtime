# Eye calibration (fork feature)

This fork adds an optional **Calibration** page to the Babble tab: SteamVR dashboard → Babble → Eye Tracking →
Calibration. Nothing changes until you run a calibration, and each one has an on/off switch and a Reset.

## Gaze (retired)

> **Retired on 2026-12-24.** The gaze correction is no longer offered or applied; only the eyelid calibration
> remains. SteamVR re-calibrates its eye model by itself each time the headset is worn, so a fixed correction goes
> stale. One run on 2026-12-22 measured the gaze about 8° off and, while it was on, pushed the gaze sent to VRChat
> about 8° to the left. A saved `pipelines.gaze.calibration` is still read, so old settings load, but it is ignored
> (`gaze::kCalibrationApplies` in `runtime/src/model/steamvr_gaze.h`). The text below describes the dormant code.
> Checked on a Steam Frame on 2026-12-25 (build dev 974b619): no gaze correction applied, eyelid calibration loaded.

Babble's gaze comes from the headset's own eye tracker, which SteamVR calibrates by itself. On some faces it is a
few degrees off, and often more up and down than sideways. Upstream only has one yaw/pitch/roll offset for both
eyes, so it cannot fix a gain error or an eye that is worse than the other.

1. Press **Start**, then close the Steam menu. A short screen explains the run and counts down.
2. Keep your head still and look at the centre of each of the 13 dots. Only the dot shows during the run, a
   little below straight ahead, and each dot takes about 2 seconds.
3. The runtime fits a correction for each eye and saves it. It only uses an offset or a full affine map
   (offset, gain and tilt) if that predicts dots it was not fitted on better than the raw gaze (leave-one-out),
   and it drops dots you did not look at.

Opening the Steam menu cancels a run. SteamVR re-learns its eye model after a restart, so redo the gaze
calibration if the gaze feels off after restarting SteamVR.

Saved as `pipelines.gaze.calibration` in `~/.config/babble-frame-runtime/settings.json`:

```json
{"enabled": true, "created": "...", "left": {"a": [1.03, 0, 0.02, 0.87], "b": [0.8, -1.5], "model": "affine",
 "raw_median_deg": 2.3, "expected_median_deg": 1.2, "dots": 13, "dropped": 0}, "right": {...}}
```

The correction is applied in the gaze pipeline in degrees, after the upstream offsets and before the scaling.
`yaw' = a0*yaw + a1*pitch + b0`, `pitch' = a2*yaw + a3*pitch + b1`, with right and up positive. Values with a gain
outside 0.5 to 2, a tilt above 0.5 or an offset above 15° are refused.

## Eyelids

Upstream learns each eye's relaxed level during the first seconds of every session and learns the closed level
from blinks. That restarts each time you put the headset on, and it can learn a too-high closed level, so a closed
eye can read 20 to 25% open.

1. Press **Start**, then close the Steam menu. A short screen explains the three steps.
2. Each step shows one word (Relax, Open wide, Close your eyes), counts down from 2 and starts with a tone; the
   first moment after the tone is ignored, so reacting a little late is fine. Keep your eyes closed until the
   double tone. Tones need `pw-play`, `paplay` or `aplay`, which SteamOS has.
3. The relaxed, wide and closed levels of each eye are saved and applied at once, without restarting tracking,
   and used from the start of every later session. The relaxed
   level still follows slow drift, but the closed level and the wide ceiling stay as measured. If the eye model has
   a Widen head, your widest look also sets the Widen gain of each eye, so full Widen is reachable.

The levels belong to one openness source (Babble or Native), and are not used with the other.

Saved as `pipelines.eye.eyelid_calibration`:

```json
{"enabled": true, "source": "model", "left": {"neutral": 0.8, "wide": 1.04, "closed": 0.18, "widen_head": 0.6},
 "right": {...}}
```

## Code

| Part | File |
|---|---|
| Fit, model choice, robust dot reading | `runtime/src/calib/gaze_fit.*` |
| The guided steps as a testable state machine | `runtime/src/calib/calibration_session.*` |
| Head-locked overlay, samples, tones | `runtime/src/calib/calibration_runner.*` |
| Per-eye correction in the gaze pipeline | `runtime/src/model/steamvr_gaze.*` |
| Seeded eyelid levels | `runtime/src/model/postprocess/eye_post.*`, `runtime/src/model/babble_eye.*` |
| Calibrate page | `runtime/src/ui/dashboard_view.*`, `runtime/src/ui/dashboard.*` |
| Tests | `runtime/tests/test_calibration.cpp`, `runtime/tests/test_dashboard.cpp` |

The overlay uses image-file overlays (`SetOverlayFromFile`). Each distinct screen (for example "starts in 5") gets
its own overlay and its own new file name, loaded once and then only shown or hidden, because SteamVR caches these
images by path: rewriting one file showed stale, flickering text. When the screen changes, the new overlay goes on
top and the old one stays under it for 0.6 s, so there is no blank frame. The dot is one more overlay that moves and
scales by its transform. Overlays are kept and hidden between runs. Every phase change is logged with its reason
(for example `countdown reset after 2.0 s: Steam menu or Babble tab opened`). A second Vulkan
uploader in the process made vrclient crash in the Babble tab's `SetOverlayTexture`, and `SetOverlayRaw` crashed
vrcompositor in our earlier dot tests, so neither is used.
