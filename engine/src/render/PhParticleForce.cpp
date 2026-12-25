#include "render/PhParticleForce.hpp"

#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhEnum<PhParticleForceKind>("ParticleForceKind")
      .module("Render")
      .value("Attract", PhParticleForceKind::Attract)
      .value("Vortex", PhParticleForceKind::Vortex)
      .value("Wind", PhParticleForceKind::Wind)
      .value("Turbulence", PhParticleForceKind::Turbulence)
      .value("Kill", PhParticleForceKind::Kill)
      .value("Surface", PhParticleForceKind::Surface)
      .value("Field", PhParticleForceKind::Field);

  PhEnum<PhParticleForceArea>("ParticleForceArea")
      .module("Render")
      .value("Everywhere", PhParticleForceArea::Everywhere)
      .value("Sphere", PhParticleForceArea::Sphere)
      .value("Box", PhParticleForceArea::Box);
}
