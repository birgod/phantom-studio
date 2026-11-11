#!/usr/bin/env python3
"""The box trackers PhCvBoxTrackingTest's real footage is compared with.

Takes a folder of frames (frame_000.png, ...), the box to start from on the
first, and writes into another folder where Python's OpenCV follows it --
box_<way>.txt, a row a frame from the second: x y width height found score.
`box_start.txt` keeps the start. ViT, Nano and DaSiamRPN run when their models
are given.

  python3 box_reference.py frames reference 250 40 70 70 \
      --vit object_tracking_vittrack_2023sep.onnx \
      --nano nanotrack_backbone_sim.onnx nanotrack_head_sim.onnx \
      --dasiamrpn dasiamrpn_model.onnx dasiamrpn_kernel_cls1.onnx \
          dasiamrpn_kernel_r1.onnx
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
    parser.add_argument("--dasiamrpn", nargs=3)
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    frames = [cv2.imread(str(p)) for p in sorted(args.frames.glob("frame_*.png"))]
    np.savetxt(args.out / "box_start.txt", [args.box], fmt="%d")

    ways = {
        "csrt": cv2.TrackerCSRT_create,
        "kcf": cv2.TrackerKCF_create,
        "mil": cv2.TrackerMIL_create,
        "mosse": cv2.legacy.TrackerMOSSE_create,
        "medianflow": cv2.legacy.TrackerMedianFlow_create,
        "tld": cv2.legacy.TrackerTLD_create,
        "boosting": cv2.legacy.TrackerBoosting_create,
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
    if args.dasiamrpn:
        def dasiamrpn():
            params = cv2.TrackerDaSiamRPN_Params()
            params.model, params.kernel_cls1, params.kernel_r1 = args.dasiamrpn
            return cv2.TrackerDaSiamRPN_create(params)
        ways["dasiamrpn"] = dasiamrpn

    for name, make in ways.items():
        tracker = make()
        tracker.init(frames[0], tuple(args.box))
        box = tuple(args.box)
        rows = []
        for frame in frames[1:]:
            found, moved = tracker.update(frame)
            if found:
                box = moved
            score = (tracker.getTrackingScore()
                     if hasattr(tracker, "getTrackingScore") else -1.0)
            rows.append([*box, int(found), score])
        np.savetxt(args.out / f"box_{name}.txt", rows, fmt="%.4f")


if __name__ == "__main__":
    main()
