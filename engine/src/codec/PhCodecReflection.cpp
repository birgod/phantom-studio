#include "Ph3dCodec.hpp"
#include "PhAudioCodec.hpp"
#include "PhImageCodec.hpp"
#include "PhPointCloudCodec.hpp"
#include "PhVideoCodec.hpp"
#include <PhReflection.hpp>

// The codec interfaces are reflected so PhCodecRegistry can discover every
// codec deriving from them. They are abstract: no constructor is declared, so
// discovery skips the bases themselves.
PH_REGISTRATION {
  PhType<PhImageCodecInterface>("ImageCodecInterface")
      .module("Codec")
      .type_meta(PhMeta::Description, "Image decode/encode codec");
  PhType<Ph3dCodecInterface>("Ph3dCodecInterface")
      .module("Codec")
      .type_meta(PhMeta::Description, "3D model decode codec");
  PhType<PhPointCloudCodecInterface>("PointCloudCodecInterface")
      .module("Codec")
      .type_meta(PhMeta::Description, "Point cloud decode/encode codec");
  PhType<PhVideoCodecInterface>("VideoCodecInterface")
      .module("Codec")
      .type_meta(PhMeta::Description, "Compressed video stream decode codec");
  PhType<PhAudioCodecInterface>("AudioCodecInterface")
      .module("Codec")
      .type_meta(PhMeta::Description, "Audio file decode/encode codec");
}
