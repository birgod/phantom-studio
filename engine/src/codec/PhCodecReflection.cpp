#include "Ph3dCodec.hpp"
#include "PhImageCodec.hpp"
#include "PhPointCloudCodec.hpp"
#include <PhReflection.hpp>

// The codec interfaces are reflected so PhCodecRegistry can discover every
// codec deriving from them. They are abstract: no constructor is declared, so
// discovery skips the bases themselves.
PH_REGISTRATION {
  PhType<PhImageCodecInterface>("PhImageCodecInterface")
      .type_meta("description", "Image decode/encode codec");
  PhType<Ph3dCodecInterface>("Ph3dCodecInterface")
      .type_meta("description", "3D model decode codec");
  PhType<PhPointCloudCodecInterface>("PhPointCloudCodecInterface")
      .type_meta("description", "Point cloud decode/encode codec");
}
