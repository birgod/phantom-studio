#include "PhHapFormat.hpp"
#include <hap.h>

avb_pixel_format phHapTextureFormatToPixelFormat(unsigned int textureFormat) {
  switch (textureFormat) {
  case HapTextureFormat_RGB_DXT1:
    return AVB_PIXEL_FORMAT_BC1_RGBA;
  case HapTextureFormat_RGBA_DXT5:
    return AVB_PIXEL_FORMAT_BC3_RGBA;
  case HapTextureFormat_YCoCg_DXT5:
    return AVB_PIXEL_FORMAT_BC3_YCOCG;
  default:
    // A_RGTC1 (Hap Alpha Only), BPTC (Hap R / HDR): same idea, different
    // blocks. Adding one is a case here plus the matching engine format.
    return AVB_PIXEL_FORMAT_UNKNOWN;
  }
}

bool phHapIsSupportedTag(uint32_t codecTag) {
  switch (codecTag) {
  case PhHapTagHap1:
  case PhHapTagHap5:
  case PhHapTagHapY:
    return true;
  default:
    return false;
  }
}
