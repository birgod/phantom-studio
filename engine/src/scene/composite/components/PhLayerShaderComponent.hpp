#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "render/PhGraphMaterial2d.hpp"
#include "render/PhGraphPasses.hpp"
#include "render/PhShaderGraphInputs.hpp"
#include "scene/composite/PhLayerComponent.hpp"

#include <memory>
#include <optional>
#include <string>

class PhLayerShaderResource;
class PhGpuCommandBuffer;

/**
 * @brief What draws with a layer shader (PhLayerShaderResource)
 *
 * The graph says how it looks; the component sets what the graph leaves open,
 * the values and the textures it names. Many share a graph, and its shader:
 * changing a value compiles nothing.
 *
 * What the graph works on is the subclass's: the picture of the layer it is on
 * (PhShaderGraphLayerComponent), or all of a canvas
 * (PhCanvasEffectLayerComponent).
 */
class PH_API PhLayerShaderComponent : public PhLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  using Textures = PhShaderGraphInputs::Textures;
  using Luts = PhShaderGraphInputs::Luts;

  ~PhLayerShaderComponent() override;

  PhLayerShaderComponent(const PhLayerShaderComponent &) = delete;
  PhLayerShaderComponent &operator=(const PhLayerShaderComponent &) = delete;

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
  // Likewise its colour lookup tables.
  Luts luts() const;
  void setLuts(const Luts &luts);
  void setLut(const std::string &name, std::shared_ptr<PhColorLutResource> lut);
  bool hasLuts() const;

  // What `values` can hold (PhCompiledGraphResource::parameters).
  PhVariant parameters() const;

  // Also once for a shader that is new: a scene that holds still draws no more
  // of its own accord.
  bool hasLiveContent() const override;
  void onUpdateContent() override;

  // Of a graph that reads what it drew a frame earlier: it starts over with
  // nothing there. Also when the scene starts or stops, when the size or the
  // graph is another, and when a switcher shows the layer anew.
  void reset();
  void onRewind() override { reset(); }

protected:
  PhLayerShaderComponent();

  void onStart() override;
  void onStop() override = 0;

  // To draw all of the node with what is given now; none while the graph has no
  // shader a layer can be drawn with.
  std::optional<PhGraphMaterial2d> newMaterial() const;

  // Draws the passes of `material` for the node's moment, and has framed() be
  // it. Opens render passes, so call it outside one.
  void drawFrame(PhGpuCommandBuffer &cb,
                 std::optional<PhGraphMaterial2d> material,
                 const PhGraphPasses::Picture &picture);
  // ⚠️ What is shown with it is drawn with this, not with what the graph has by
  // then: that shader would read passes that are another's.
  const std::optional<PhGraphMaterial2d> &framed() const;
  // How long that frame took, in seconds.
  double frameTime() const;
};
