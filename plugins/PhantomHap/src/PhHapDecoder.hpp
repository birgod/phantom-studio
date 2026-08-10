#pragma once

#include <avbridge.h>

// The avbridge custom video decoder for HAP. Registered process-wide while the
// plugin is loaded, which is all it takes for every backend that can hand over
// compressed video packets (FFmpeg, GStreamer, AVFoundation) to play HAP.
//
// Everything here is CPU work -- snappy plus a memcpy of the blocks. Whether
// those blocks are uploaded as they are, resolved through a shader, or
// decompressed is decided by the engine, which is the side that knows the GPU.
const avb_video_decoder_plugin *phHapDecoderPlugin();
