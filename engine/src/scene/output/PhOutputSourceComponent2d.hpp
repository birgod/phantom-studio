#pragma once

#include "PhApi.hpp"
#include "PhComponent2d.hpp"
#include "PhRef.hpp"
#include "PhTextureProvider2d.hpp"
#include <memory>
#include <string>

class PhTextureResource;

/**
 * @brief What a screen shows: the routing half of an output
 *
 * Names a picture somewhere in the project and hands it to the node's renderer.
 * Everything else about the slice -- where on the screen, cropped how, warped,
 * blended -- is the ordinary 2D components beside this one.
 *
 * **The reference points one way.** The output scene names what it wants; the
 * content scene is not told it is being shown and holds nothing pointing back.
 * That is what makes routing readable: one place lists every screen and what
 * feeds it, and closing the output scene leaves no trace in the content.
 *
 * A resource could not do this -- an asset is authored without a scene, so
 * resource/ may not look one up (PhSourceLayoutTest enforces it). A scene
 * component may, which is why the lookup lives here.
 */
class PH_API PhOutputSourceComponent2d : public PhComponent2d,
                                         public PhTextureProvider2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhOutputSourceComponent2d();
  ~PhOutputSourceComponent2d() override;

  PhOutputSourceComponent2d(const PhOutputSourceComponent2d &) = delete;
  PhOutputSourceComponent2d &
  operator=(const PhOutputSourceComponent2d &) = delete;

  // A canvas in another scene: its asset path and the canvas node's id. Both
  // survive save and load, unlike a runtime scene id, so the reference stays
  // meaningful while that scene is closed -- there is simply nothing to show
  // until it opens.
  void setSourceScene(const std::string &assetPath);
  const std::string &getSourceScene() const;
  void setSourceCanvas(const std::string &nodeId);
  const std::string &getSourceCanvas() const;

  // Or a texture asset: a 3D camera's render target, a movie, a camera, a
  // stream. Used when no canvas is named -- a named canvas wins, so there is
  // one answer rather than two competing ones.
  void setSourceTexture(PhSharedRef<PhTextureResource> texture);
  PhSharedRef<PhTextureResource> getSourceTexture() const;

  // Human-readable one-liner for the routing table ("show.scene / Main").
  std::string describeSource() const;

  PhTextureResource *texture() const override;

  bool hasLiveContent() const override { return true; }
  void onUpdateContent() override;
  void onUnload() override;
};
