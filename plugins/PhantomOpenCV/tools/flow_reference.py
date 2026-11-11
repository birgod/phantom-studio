#!/usr/bin/env python3
"""The optical flow PhCvOpticalFlowTest's real footage is compared with.

Takes a folder of frames (frame_000.png, frame_001.png, ...) and writes, into
another folder, what Python's OpenCV finds between each frame and the next --
the same ways with the same settings as the plugin (PhCvOpticalFlow.cpp):

  dis_<q>_<i>.flo        OpenCV DIS, q = 0 Fast / 1 Balanced / 2 Fine
  farneback_<q>_<i>.flo  OpenCV Farneback
  lk_<i>.txt             Lucas-Kanade: the points of lk_seed.txt followed to
                         frame i, a row each -- x y found

`.flo` is the Middlebury format (b"PIEH", width, height, then (dx, dy) a
pixel as float32). Each sequence goes on from the flow before, as the plugin's
does. Make the frames with ffmpeg, so the engine and this read the same:

  ffmpeg -ss 2 -i test2.m4v -frames:v 30 -vf scale=360:240:flags=area \
      frames/frame_%03d.png
  python3 flow_reference.py frames reference
"""

import sys
from pathlib import Path

import cv2
import numpy as np


def write_flo(path: Path, flow: np.ndarray) -> None:
    h, w = flow.shape[:2]
    with open(path, "wb") as f:
        f.write(b"PIEH")
        np.array([w, h], dtype=np.int32).tofile(f)
        flow.astype(np.float32).tofile(f)


def dis_for(quality: int, width: int, height: int):
    preset = [cv2.DISOpticalFlow_PRESET_ULTRAFAST,
              cv2.DISOpticalFlow_PRESET_FAST,
              cv2.DISOpticalFlow_PRESET_MEDIUM][quality]
    dis = cv2.DISOpticalFlow_create(preset)
    # As the plugin: finer on a small picture, until its finest level is at
    # least 80 pixels across.
    scale = dis.getFinestScale()
    while scale > 0 and (min(width, height) >> scale) < 80:
        scale -= 1
    dis.setFinestScale(scale)
    return dis


FARNEBACK = [  # levels, window, iterations, poly_n, poly_sigma
    (3, 9, 2, 5, 1.2),
    (3, 15, 3, 5, 1.2),
    (5, 21, 5, 7, 1.5),
]


def main() -> None:
    frames_dir, out_dir = Path(sys.argv[1]), Path(sys.argv[2])
    out_dir.mkdir(parents=True, exist_ok=True)
    paths = sorted(frames_dir.glob("frame_*.png"))
    greys = [cv2.cvtColor(cv2.imread(str(p)), cv2.COLOR_BGR2GRAY)
             for p in paths]
    h, w = greys[0].shape

    for q in range(3):
        dis = dis_for(q, w, h)
        flow = None
        for i in range(1, len(greys)):
            flow = dis.calc(greys[i - 1], greys[i], flow)
            write_flo(out_dir / f"dis_{q}_{i:03d}.flo", flow)

        levels, window, iterations, poly_n, sigma = FARNEBACK[q]
        flow = None
        for i in range(1, len(greys)):
            flags = cv2.OPTFLOW_USE_INITIAL_FLOW if flow is not None else 0
            flow = cv2.calcOpticalFlowFarneback(
                greys[i - 1], greys[i], flow, 0.5, levels, window, iterations,
                poly_n, sigma, flags)
            write_flo(out_dir / f"farneback_{q}_{i:03d}.flo", flow)

    # Lucas-Kanade from the corners test.py of 2020 looked for, followed with
    # the plugin's window and levels and checked forward and back (1 pixel).
    seed = cv2.goodFeaturesToTrack(greys[0], maxCorners=100, qualityLevel=0.01,
                                   minDistance=7, blockSize=7).reshape(-1, 2)
    np.savetxt(out_dir / "lk_seed.txt", seed, fmt="%.4f")
    criteria = (cv2.TERM_CRITERIA_COUNT | cv2.TERM_CRITERIA_EPS, 30, 0.01)
    points = seed.astype(np.float32).copy()
    found = np.ones(len(points), dtype=bool)
    for i in range(1, len(greys)):
        live = np.where(found)[0]
        if len(live):
            start = points[live].reshape(-1, 1, 2)
            moved, st, _ = cv2.calcOpticalFlowPyrLK(
                greys[i - 1], greys[i], start, None, winSize=(21, 21),
                maxLevel=3, criteria=criteria)
            back, st2, _ = cv2.calcOpticalFlowPyrLK(
                greys[i], greys[i - 1], moved, None, winSize=(21, 21),
                maxLevel=3, criteria=criteria)
            error = np.linalg.norm(back.reshape(-1, 2) - start.reshape(-1, 2),
                                   axis=1)
            kept = (st.ravel() == 1) & (st2.ravel() == 1) & (error <= 1.0)
            points[live[kept]] = moved.reshape(-1, 2)[kept]
            found[live[~kept]] = False
        rows = np.column_stack([points, found.astype(np.float32)])
        np.savetxt(out_dir / f"lk_{i:03d}.txt", rows, fmt="%.4f")


if __name__ == "__main__":
    main()
