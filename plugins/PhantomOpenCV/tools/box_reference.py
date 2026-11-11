#!/usr/bin/env python3
"""The box trackers PhCvBoxTrackingTest's real footage is compared with.

Takes a folder of frames (frame_000.png, ...), the box to start from on the
first, and writes into another folder where Python's OpenCV follows it --
box_<way>.txt, a row a frame from the second: x y width height found score.
`box_start.txt` keeps the start. ViT and Nano run when their models are given.

  python3 box_reference.py frames reference 250 40 70 70 \
      --vit object_tracking_vittrack_2023sep.onnx \
      --nano nanotrack_backbone_sim.onnx nanotrack_head_sim.onnx
"""

import argparse
from pathlib import Path

import cv2
import numpy as np


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("frames", type=Path)
    parser.add_argument("out", type=Path)
    parser.add_argument("box", type=int, nargs=4)
    parser.add_argument("--vit")
    parser.add_argument("--nano", nargs=2)
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    frames = [cv2.imread(str(p)) for p in sorted(args.frames.glob("frame_*.png"))]
    np.savetxt(args.out / "box_start.txt", [args.box], fmt="%d")

    ways = {
        "csrt": cv2.TrackerCSRT_create,
        "kcf": cv2.TrackerKCF_create,
        "mil": cv2.TrackerMIL_create,
    }
    if args.vit:
        def vit():
            params = cv2.TrackerVit_Params()
            params.net = args.vit
            return cv2.TrackerVit_create(params)
        ways["vit"] = vit
    if args.nano:
        def nano():
            params = cv2.TrackerNano_Params()
            params.backbone, params.neckhead = args.nano
            return cv2.TrackerNano_create(params)
        ways["nano"] = nano

    for name, make in ways.items():
        tracker = make()
        tracker.init(frames[0], tuple(args.box))
        box = tuple(args.box)
        rows = []
        for frame in frames[1:]:
            found, moved = tracker.update(frame)
            if found:
                box = moved
            rows.append([*box, int(found), tracker.getTrackingScore()])
        np.savetxt(args.out / f"box_{name}.txt", rows, fmt="%.4f")


if __name__ == "__main__":
    main()
