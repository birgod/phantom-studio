#include "PhCodecs.hpp"

PhCodecRegistry<PhImageCodecInterface> &PhImageCodecs() {
  static PhCodecRegistry<PhImageCodecInterface> registry(
      "ImageCodecInterface");
  return registry;
}

PhCodecRegistry<Ph3dCodecInterface> &Ph3dCodecs() {
  static PhCodecRegistry<Ph3dCodecInterface> registry("Ph3dCodecInterface");
  return registry;
}

PhCodecRegistry<PhPointCloudCodecInterface> &PhPointCloudCodecs() {
  static PhCodecRegistry<PhPointCloudCodecInterface> registry(
      "PointCloudCodecInterface");
  return registry;
}
