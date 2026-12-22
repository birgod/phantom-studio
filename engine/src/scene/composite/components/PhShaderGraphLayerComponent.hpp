#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "render/PhShaderGraphInputs.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/components/PhMaterialProvider2d.hpp"

#include <memory>
#include <string>

class PhLayerShaderResource;
class PhGpuCommandBuffer;
class PhMaterial2d;

/**
 * @brief Draws the layer it is on with a layer shader (PhLayerShaderResource)
 *
 * The graph works on whatever the node's texture source shows (a picture, a
 * movie, a camera, a canvas), or makes a picture of its own on a node without
 * one. The graph says how it looks; the component sets what the graph leaves
 * open, the values and the textures it names. Many layers share a graph, and
 * its shader: changing a value compiles nothing.
 *
 * **It is the layer's material**, like a colour adjustment: one a node, and
 * not beside what brings a material of its own (text, a vector shape). Those
 * are worked on the way a group is, on a canvas that a layer shows.
 *
 * Until the graph has a shader the layer shows its picture as it is, and
 * nothing when it has none.
 */
class PH_API PhShaderGraphLayerComponent : public PhLayerComponent,
                                           public PhMaterialProvider2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  using Textures = PhShaderGraphInputs::Textures;

  PhShaderGraphLayerComponent();
  ~PhShaderGraphLayerComponent() override;

  PhShaderGraphLayerComponent(const PhShaderGraphLayerComponent &) = delete;
  PhShaderGraphLayerComponent &
  operator=(const PhShaderGraphLayerComponent &) = delete;

  PhRef<PhLayerShaderResource> graph() const;
  void setGraph(PhRef<PhLayerShaderResource> graph);

  // By the names the graph gives them: a number, or a list of them for a
  // vector or a colour. One left out has the graph's own default, and one the
  // graph no longer has is kept, for when it does again.
  const PhVariant &values() const;
  void setValues(const PhVariant &values);
  void setValue(const std::string &name, const PhVariant &value);

  // The graph's textures by name, the ones not chosen among them as null.
  Textures textures() const;
  void setTextures(const Textures &textures);
  void setTexture(const std::string &name,
                  std::shared_ptr<PhTextureResource> texture);

  // What `values` can hold (PhCompiledGraphResource::parameters).
  PhVariant parameters() const;

  // Also once for a shader that is new: a scene that holds still draws no more
  // of its own accord.
  bool hasLiveContent() const override;
  void onUpdateContent() override;

  // What the graph draws before the layer (PhShaderGraphProgram::passes).
  void renderOffscreen2d(PhGpuCommandBuffer &cb) override;

  // Of a graph that reads what it drew a frame earlier: it starts over with
  // nothing there. Also when the scene starts or stops, when the layer or the
  // graph is another, and when a switcher shows the layer anew.
  void reset();
  void onRewind() override { reset(); }

  // PhMaterialProvider2d.
  PhMaterial2d *material() const override;

protected:
  void onStart() override;
  void onStop() override;
};
