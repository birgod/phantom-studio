#pragma once

#include "reflection/PhApi.hpp"
#include "scene/PhSceneProgram.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/components/PhTextureProvider2d.hpp"

#include <memory>
#include <string>

// What of a Scene Flow a Program layer shows.
enum class PhProgramShows {
  Program, // what is on
  Preview, // what was made ready and waits to be taken
};

/**
 * @brief A layer that shows what a Scene Flow has on
 *
 * The standing picture of a show: the states of a flow come and go, and this
 * stays, so the outputs are put on a canvas with this on it, in a scene that is
 * always on (PhAlwaysOnNode). It shows the picture of the state that is on and,
 * as another takes over, the two of them mixed as the way between them says
 * (PhSceneTransitionNode).
 *
 * It is a picture like any other layer's: what is beside it on the node crops,
 * warps and blends it, and a canvas may have several, one for each projector.
 *
 * All of the picture is seen, as large as the layer has room for it; a camera's
 * is of the layer's shape in the first place. Between changes the picture is
 * the state's own, and nothing is drawn twice; during one, both are drawn at
 * the layer's size and mixed.
 *
 * As a **preview** it shows the state that is made ready instead, as its scenes
 * are before they begin, and nothing while there is none: for a canvas that
 * only whoever runs the show sees.
 *
 * A state whose picture is of the scene this is in shows nothing: a canvas
 * cannot be drawn with itself.
 */
class PH_API PhProgramLayerComponent : public PhLayerComponent,
                                       public PhTextureProvider2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhProgramLayerComponent();
  ~PhProgramLayerComponent() override;

  PhProgramLayerComponent(const PhProgramLayerComponent &) = delete;
  PhProgramLayerComponent &operator=(const PhProgramLayerComponent &) = delete;

  // The asset id of the flow; empty for the one that plays, the first if there
  // are several.
  void setSourceFlow(const std::string &flowAsset);
  const std::string &sourceFlow() const;
  std::string sourceFlowOptions() const;
  PhProgramShows shows() const;
  void setShows(PhProgramShows shows);

  // Whether one state is taking over from another just now.
  bool isChanging() const;
  // Of the state that is on, or coming in; empty while it shows nothing.
  PhScenePicture shownPicture() const;
  // That picture's own pixels.
  PhVector2f shownSize() const;

  PhTextureResource *providedTexture() const override;
  PhRectf contentRect() const override;
  // None: the layer keeps its size, whatever the next state's picture is like.
  PhRectf wholeRect() const override { return {0.0f, 0.0f, 0.0f, 0.0f}; }

  PhVector2f preferredLayerSize() const override;
  bool hasLiveContent() const override;
  void onUpdateContent() override;
  void renderOffscreen2d(PhGpuCommandBuffer &cb) override;
  void onStop() override;
  void onUnload() override;
};
