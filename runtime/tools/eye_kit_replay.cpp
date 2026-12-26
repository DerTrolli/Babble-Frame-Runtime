// Replays stored eye pictures through the eye kit (stage 1 and stage 2) exactly as the runtime does, and prints the RAW
// model outputs of every frame as CSV: no squint guard, no pupil tracker, no calibration, no filter.
//
// Input (stdin): raw 8-bit gray frames of the recorder's eye.mkv, each 2*W x H (default 800 x 400). The left half is
// the canonical view 0; the right half is upside down and is flipped vertically, as BabbleEye::canonical() does.
//   ffmpeg -v error -i eye.mkv -f rawvideo -pix_fmt gray - | eye_kit_replay stage1.pte stage2.pte > raw.csv
// Output (stdout): frame,t_s,then for e0 and e1: lid,cx,cy,mm,widen,squint. Index e0 is view 0 and e1 is view 1; which
// of them is the wearer's left or right eye is not decided here (see the runtime's babble_swap).
// Options: --w N --h N (one view; default 400), --fps F (default 15; t_s = frame / F), --crop N (stage 2 crop, 0 as in
// the runtime), --max N (stop after N frames).
//
// This is an offline test tool. It is not part of the runtime and the headset never runs it. Pictures stay with the
// caller; only the CSV is written.
#include "model/eye_kit.h"
#include "model/executorch_runner.h"
#include "model/image_ops.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using namespace babble;

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: eye_kit_replay <stage1.pte> <stage2.pte> [--w N] [--h N] [--fps F] [--crop N] [--max N]\n");
        return 2;
    }
    uint32_t w = 400, h = 400, crop = 0;
    double fps = 15.0;
    long max_frames = -1;
    for (int i = 3; i + 1 < argc; i += 2) {
        const std::string a = argv[i];
        if (a == "--w") w = uint32_t(atoi(argv[i + 1]));
        else if (a == "--h") h = uint32_t(atoi(argv[i + 1]));
        else if (a == "--fps") fps = atof(argv[i + 1]);
        else if (a == "--crop") crop = uint32_t(atoi(argv[i + 1]));
        else if (a == "--max") max_frames = atol(argv[i + 1]);
        else {
            fprintf(stderr, "unknown option %s\n", a.c_str());
            return 2;
        }
    }
    if (w == 0 || h == 0 || fps <= 0) {
        fprintf(stderr, "bad size or fps\n");
        return 2;
    }
    ExecuTorchRunner::set_threads(1);
    EyeKit kit;
    if (!kit.load(argv[1], argv[2], crop)) {
        fprintf(stderr, "cannot load the models\n");
        return 1;
    }
    fprintf(stderr, "stage 1 res %u, stage 2 crop %u px -> %u, widen %d, squint %d\n", kit.res(), kit.crop_px(), kit.crop_res(),
            int(kit.has_widen()), int(kit.has_squint()));

    const size_t stride = size_t(2) * w;
    std::vector<uint8_t> frame(stride * h), flip(size_t(w) * h);
    printf("frame,t_s");
    for (int e = 0; e < 2; e++)
        printf(",e%d_lid,e%d_cx,e%d_cy,e%d_mm,e%d_widen,e%d_squint", e, e, e, e, e, e);
    printf("\n");

    long n = 0;
    while (max_frames < 0 || n < max_frames) {
        if (fread(frame.data(), 1, frame.size(), stdin) != frame.size())
            break;
        std::array<img::View, 2> views;
        views[0] = {frame.data(), w, h, uint32_t(stride)};
        // The right half is upside down: a vertical flip makes it canonical (rot90(2) and a mirror are the same).
        img::flip_vertical({frame.data() + w, w, h, uint32_t(stride)}, {flip.data(), w, h, w});
        views[1] = {flip.data(), w, h, w};
        const uint64_t t_ns = uint64_t(double(n) / fps * 1e9);
        EyeKit::Result r;
        if (!kit.run(views, r, t_ns)) {
            fprintf(stderr, "frame %ld: run failed\n", n);
            return 1;
        }
        printf("%ld,%.4f", n, double(n) / fps);
        for (int e = 0; e < 2; e++)
            printf(",%.5f,%.3f,%.3f,%.4f,%.5f,%.5f", r.lid[e], r.x[e], r.y[e], r.mm[e], r.widen[e], r.squint[e]);
        printf("\n");
        n++;
    }
    fprintf(stderr, "%ld frames\n", n);
    return 0;
}
