#include "scene/PhParticleHost.hpp"

PH_REGISTRATION {
  PhEnum<PhParticleSpace>("ParticleSpace")
      .module("Scene")
      .value("World", PhParticleSpace::World)
      .value("Local", PhParticleSpace::Local);

  PhEnum<PhParticleSourceArea>("ParticleSourceArea")
      .module("Scene")
      .value("Opaque", PhParticleSourceArea::Opaque)
      .value("Bright", PhParticleSourceArea::Bright);
}
