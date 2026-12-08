#pragma once

// Engine-internal helpers that turn libavbridge frames into PhImages, shared
// by PhMediaDecoder and PhMediaStreamDecoder. Not exported: libavbridge lives
// inside PhEngine and plugins reach it only through those classes.

#include "core/PhImage.hpp"

#include <avbridge.h>

#include <memory>

class PhVideoFramePool;

// The YUV encoding a frame declares, with the usual guess when it declares
// nothing: BT.709 for HD and up, BT.601 below, video range.
PhYuvEncoding phAvbYuvEncoding(const avb_video_frame &frame);

// What a frame's colours mean: its primaries and transfer, BT.709 SDR where
// it says nothing (and BT.601's primaries, which are close enough to it).
PhColorSpace phAvbColorSpace(const avb_video_frame &frame);

// A CPU NV12 or P010 frame as a PhImage of the same format, planes packed the
// way PhImage lays them out and the frame's YUV encoding and colour space
// attached. Null when the frame is neither.
std::shared_ptr<PhImage> phAvbFrameToYuv(const avb_video_frame &frame,
                                         PhVideoFramePool &pool);
