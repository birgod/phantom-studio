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

// A CPU NV12 frame as an NV12 PhImage, planes packed the way PhImage lays them
// out and the frame's YUV encoding attached. Null when the frame is not one.
std::shared_ptr<PhImage> phAvbFrameToNv12(const avb_video_frame &frame,
                                          PhVideoFramePool &pool);
