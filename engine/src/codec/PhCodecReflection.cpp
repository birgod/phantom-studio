#include "Ph3dCodec.hpp"
#include "PhImageCodec.hpp"
#include "PhPointCloudCodec.hpp"
#include <PhReflection.hpp>

// The codec interfaces are reflected so PhCodecRegistry can discover every
// codec deriving from them. They are abstract: no constructor is declared, so
// discovery skips the bases themselves.
PH_REGISTRATION {
  PhType<PhImageCodecInterface>("PhImageCodecInterface")
      .module("Phantom.Codec")
      .type_meta(PhMeta::Description, "Image decode/encode codec");
  PhType<Ph3dCodecInterface>("Ph3dCodecInterface")
      .module("Phantom.Codec")
      .type_meta(PhMeta::Description, "3D model decode codec");
  PhType<PhPointCloudCodecInterface>("PhPointCloudCodecInterface")
      .module("Phantom.Codec")
      .type_meta(PhMeta::Description, "Point cloud decode/encode codec");
}
