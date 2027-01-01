#pragma once

#include "core/PhRef.hpp"
#include "core/PhSnapshot.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhParticleSettings.hpp"
#include "render/PhShaderGraphInputs.hpp"
#include "resource/PhResource.hpp"

#include <memory>
#include <string>

class PhMesh3dResource;
class PhParticleGraphResource;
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
  // Of its matter: what there was to set before there were others.
  bool isLiquid() const;
  void setLiquid(bool liquid);

  // What each particle shows. A soft disc without one.
  PhRef<PhTextureResource> texture() const;
  void setTexture(PhRef<PhTextureResource> texture);

  // In 3D, each a copy of this mesh rather than a picture facing the camera.
  PhRef<PhMesh3dResource> mesh() const;
  void setMesh(PhRef<PhMesh3dResource> mesh);
  // What the mesh is made of. Plain white without one.
  PhRef<PhSurfaceMaterial3dResource> material() const;
  void setMaterial(PhRef<PhSurfaceMaterial3dResource> material);

  // What has a say in how they are born and move on top of the settings, and
  // the values and textures it asks for by name (PhShaderGraphInputs).
  PhRef<PhParticleGraphResource> graph() const;
  void setGraph(PhRef<PhParticleGraphResource> graph);
  const PhVariant &graphValues() const { return _graph.values(); }
  void setGraphValues(const PhVariant &values);
  void setGraphValue(const std::string &name, const PhVariant &value);
  PhShaderGraphInputs::Textures graphTextures() const {
    return _graph.textures();
  }
  void setGraphTextures(const PhShaderGraphInputs::Textures &textures);
  void setGraphTexture(const std::string &name,
                       std::shared_ptr<PhTextureResource> texture);
  PhShaderGraphInputs::Luts graphLuts() const { return _graph.luts(); }
  void setGraphLuts(const PhShaderGraphInputs::Luts &luts);
  void setGraphLut(const std::string &name,
                   std::shared_ptr<PhColorLutResource> lut);
  PhVariant graphParameters() const { return _graph.parameters(); }
  const PhShaderGraphInputs &graphInputs() const { return _graph; }

private:
  PhShaderGraphInputs _graph;
  PhSnapshot<PhParticleSettings> _settings;
  PhRef<PhTextureResource> _texture;
  PhRef<PhMesh3dResource> _mesh;
  PhRef<PhSurfaceMaterial3dResource> _material;
};
