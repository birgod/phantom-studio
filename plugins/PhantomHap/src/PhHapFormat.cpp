#include "PhHapFormat.hpp"

#include <hap.h>

PhPixelFormat phHapTextureFormatToPixelFormat(unsigned int textureFormat) {
  switch (textureFormat) {
  case HapTextureFormat_RGB_DXT1:
    return PhPixelFormat::BC1_RGB;
  case HapTextureFormat_RGBA_DXT5:
    return PhPixelFormat::BC3_RGBA;
  case HapTextureFormat_YCoCg_DXT5:
    return PhPixelFormat::BC3_YCoCg;
  case HapTextureFormat_A_RGTC1:
    // Only ever seen as Hap Q Alpha's second texture here; Hap Alpha Only
    // (a lone BC4 frame) would need its own single-plane engine format.
    return PhPixelFormat::BC4_R;
  default:
    // BPTC (Hap R / HDR): same idea, different blocks. Adding one is a case
    // here plus the matching engine format.
    return PhPixelFormat::Unknown;
  }
}

bool phHapIsSupportedTag(uint32_t codecTag) {
  switch (codecTag) {
  case PhHapTagHap1:
  case PhHapTagHap5:
  case PhHapTagHapY:
  case PhHapTagHapM:
    return true;
  default:
    return false;
  }
}
