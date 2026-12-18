# Third-party notices

This fork stays under the **GNU General Public License v3.0** (see [LICENSE](LICENSE)), like the project it is
based on. It is a fork of [Project Babble's Babble Frame Runtime](https://github.com/Project-Babble/Babble-Frame-Runtime),
and the credit for the runtime belongs to Project Babble. The fork's additions (eye calibration, see
[CALIBRATION.md](CALIBRATION.md) and [FORK.md](FORK.md)) are also GPL-3.0. It is part of Trolli Tools:
https://github.com/DerTrolli/frame-hand-tests

The table lists what is bundled in `third_party/` and `runtime/resources/` and what is established from the files in
this repository. "Not established" means the licence or origin is not shown by a file in the tree or by the upstream
repository page, so it is not guessed here. Check the upstream source before you redistribute such an item.

| Item | Where | Licence | Source |
|---|---|---|---|
| OpenVR SDK 2.15.6 (headers, `libopenvr_api.so` for linuxarm64) | `third_party/openvr/` | Valve's BSD-style licence, in `third_party/openvr/LICENSE` ("Copyright (c) 2015, Valve Corporation") | Valve; version in `third_party/openvr/VERSION` |
| nlohmann/json | `third_party/nlohmann_json/` (git submodule, empty until `git submodule update --init`) | Not established (no licence file in the tree) | https://github.com/nlohmann/json.git (from `.gitmodules`) |
| doctest | `third_party/doctest/` (git submodule) | Not established (no licence file in the tree) | https://github.com/doctest/doctest.git |
| stb (`stb_image_write.h` and others) | `third_party/stb/` (git submodule) | Not established (no licence file in the tree) | https://github.com/nothings/stb.git |
| ExecuTorch | `third_party/executorch/` (git submodule) | Not established (no licence file in the tree) | https://github.com/pytorch/executorch.git |
| Noto Sans Regular and Medium (fonts) | `runtime/resources/fonts/` | SIL Open Font License 1.1, in `runtime/resources/fonts/OFL.txt` | "Copyright 2022 The Noto Project Authors" (https://github.com/notofonts/latin-greek-cyrillic) |
| Fluent icons (`fluent_*.svg`, `fluent_*.png`) | `runtime/resources/icons/` | MIT, in `LICENSE-fluent.txt` ("Copyright (c) 2020 Microsoft Corporation") | https://github.com/microsoft/fluentui-system-icons, via the geometry in Baballonia's `Icons.axaml` (see `FLUENT-ICONS.md`) |
| Babble Frame Runtime logo (`bfr_logo*.svg`, `bfr_logo_*.png`) | `runtime/resources/icons/` | Not established | Project Babble (the logo ships in the upstream repository; no licence stated) |
| Models `eye_kit_stage1_fp16.pte`, `eye_kit_stage2_fp16.pte`, `face_mono_224_fp16.pte`, `fusionnet_int8_xnnpack_qat_linear.pte` | `runtime/resources/models/` | Not established | Shipped by Project Babble. The upstream README calls them "prototypes" and gives no licence or origin. |
| `VRCFaceTracking.Baballonia_v4.0.0.zip` (module DLL, `module.json`, `BabbleConfig.json`) | repository root | Not established | The upstream README links this file as the required VRCFT module. No licence or origin is stated. |
| Calibration tones | written at run time by the runtime | Part of this fork (GPL-3.0) | Generated sine tones, no bundled audio |

The fork's `tools/` scripts and `runtime/src/calib/` are original to the fork and GPL-3.0. The UI icons are credited
to Microsoft above because upstream took them from Baballonia, which took them from Fluent System Icons.
