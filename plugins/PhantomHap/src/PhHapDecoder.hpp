#pragma once

#include <PhVideoDecoderCodec.hpp>

// The engine custom video decoder for HAP. Registered process-wide while the
// plugin is loaded; PhEngine privately adapts it to the active media backend.
//
// Everything here is CPU work -- snappy plus a memcpy of the blocks. Whether
// those blocks are uploaded as they are, resolved through a shader, or
// decompressed is decided by the engine, which is the side that knows the GPU.
const PhVideoDecoderCodec *phHapDecoderCodec();
