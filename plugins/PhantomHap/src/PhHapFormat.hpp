#pragma once

#include <avbridge.h>
#include <cstdint>

// The HAP variants this plugin decodes, and how each maps onto an avbridge
// pixel format. HAP is a container for GPU block formats: decoding is snappy
// decompression, and the blocks come out as they went in.
//
// Hap Q Alpha (HapM) carries two textures per frame -- scaled YCoCg plus a BC4
// alpha -- which avbridge expresses as a two-plane frame. Hap R (Hap7, BC7) is
// still absent; can_decode() declines it rather than returning half a frame.

// Container fourccs, as they appear in a QuickTime sample entry (codec_tag) or
// a GStreamer "variant" field.
enum : uint32_t {
  PhHapTagHap1 = 0x31706148, // 'Hap1' -- Hap         (RGB DXT1)
  PhHapTagHap5 = 0x35706148, // 'Hap5' -- Hap Alpha   (RGBA DXT5)
  PhHapTagHapY = 0x59706148, // 'HapY' -- Hap Q       (scaled YCoCg DXT5)
  PhHapTagHapM = 0x4D706148, // 'HapM' -- Hap Q Alpha (+ BC4 alpha plane)
};

// The avbridge format for a HapTextureFormat constant, or UNKNOWN when this
// plugin does not handle it. The frame itself is the authority: a file's
// container tag can disagree with what the sections actually hold.
avb_pixel_format phHapTextureFormatToPixelFormat(unsigned int textureFormat);

// Whether a container fourcc names a variant this plugin decodes. A stream with
// no tag (some backends do not supply one) is not rejected here -- the frame
// header settles it once the first packet arrives.
bool phHapIsSupportedTag(uint32_t codecTag);
