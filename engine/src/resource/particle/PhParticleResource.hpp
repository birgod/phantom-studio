#pragma once

#include "core/PhRef.hpp"
#include "core/PhSnapshot.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhParticleSettings.hpp"
#include "resource/PhResource.hpp"

#include <memory>

class PhMesh3dResource;
class PhSurfaceMaterial3dResource;
class PhTextureResource;

// A kind of particle (PhParticleSettings) as an asset: what an emitter in a
// scene sends out, and any number of them may share.
class PH_API PhParticleResource : public PhResource {
public:
  PhParticleResource();
  ~PhParticleResource() override;

  // What is there now, whole: replaced by an edit rather than changed, so a
  // different pointer is a different answer.
  std::shared_ptr<const PhParticleSettings> settings() const {
    return _settings.get();
  }
  void setSettings(PhParticleSettings settings);

  // What each particle shows. A soft disc without one.
  PhRef<PhTextureResource> texture() const;
  void setTexture(PhRef<PhTextureResource> texture);

  // In 3D, each a copy of this mesh rather than a picture facing the camera.
  PhRef<PhMesh3dResource> mesh() const;
  void setMesh(PhRef<PhMesh3dResource> mesh);
  // What the mesh is made of. Plain white without one.
  PhRef<PhSurfaceMaterial3dResource> material() const;
  void setMaterial(PhRef<PhSurfaceMaterial3dResource> material);

private:
  PhSnapshot<PhParticleSettings> _settings;
  PhRef<PhTextureResource> _texture;
  PhRef<PhMesh3dResource> _mesh;
  PhRef<PhSurfaceMaterial3dResource> _material;
};
