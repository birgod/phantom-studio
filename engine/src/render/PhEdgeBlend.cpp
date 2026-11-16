#include "render/PhEdgeBlend.hpp"

#include "reflection/PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhEdgeBlend>("EdgeBlend")
      .module("Render")
      .constructor<>()
      .property("widthL", &PhEdgeBlend::widthL)
      .property("widthR", &PhEdgeBlend::widthR)
      .property("widthT", &PhEdgeBlend::widthT)
      .property("widthB", &PhEdgeBlend::widthB)
      .property("gammaL", &PhEdgeBlend::gammaL)
      .property("gammaR", &PhEdgeBlend::gammaR)
      .property("gammaT", &PhEdgeBlend::gammaT)
      .property("gammaB", &PhEdgeBlend::gammaB);
}
