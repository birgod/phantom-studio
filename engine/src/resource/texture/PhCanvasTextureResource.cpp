#include "resource/texture/PhCanvasTextureResource.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhPicturesShown.hpp"

PhCanvasTextureResource::PhCanvasTextureResource()
    : PhTextureResource(PhTextureWrap::ClampToEdge) {}
PhCanvasTextureResource::~PhCanvasTextureResource() = default;

void PhCanvasTextureResource::publish(std::shared_ptr<PhGpuTexture> texture,
                                      uint64_t picture) {
  adoptGpuTexture(std::move(texture));
  _picture = picture;
}

bool PhCanvasTextureResource::isDrawnAnew() const {
  const uint64_t picture = _picture;
  return picture == 0 || PhPicturesShown::isNew(this, picture);
}

void PhCanvasTextureResource::prepareGpuResources() {
  // Nothing to create: the canvas owns the texture and hands it over when it
  // has one. Until then there is nothing to show, which is the honest answer
  // for a canvas whose scene is not open.
}

PH_REGISTRATION {
  // No constructor on purpose: it is not something a user creates. The type is
  // registered so a published frame still describes itself to the property
  // panel and to reflection-driven tools.
  PhType<PhCanvasTextureResource>("CanvasTextureResource")
      .module("Resource")
      .base<PhTextureResource>();
}
