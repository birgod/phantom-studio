#include "scene/3d/PhPostEffect3d.hpp"

#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhPostEffect3d>("PostEffect3d")
      .module("Scene3d")
      .base<PhComponent3d>();
}
