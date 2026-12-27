#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

class PhComponent;
class PhLayer;
class PhSceneNode;

// Makes the SVG, the text or the Lottie animation on a layer
// (PhSvgLayerComponent, PhTextLayerComponent, PhLottieLayerComponent) layers
// under it, one for each of its shapes and texts, to be edited and animated as
// any other (PhShapeLayers, PhLottieLayers). They look as it does at the size
// it has, and what moves in an animation does so by a Timeline the layer gets.
// A text is one of shapes then, as its letters are just now, without what moved
// them. The layer stays with all else on it, and
// what is under it already stays over them. The file is not touched, and what
// becomes of it is nothing to them. Fonts its texts are in become assets of the
// project (phFontAssetOf) as the command is made, and stay when it is undone.
class PH_API PhConvertToShapesCommand : public PhCommand {
public:
  explicit PhConvertToShapesCommand(PhSceneNode *node);
  ~PhConvertToShapesCommand() override;

  PhConvertToShapesCommand(const PhConvertToShapesCommand &) = delete;
  PhConvertToShapesCommand &
  operator=(const PhConvertToShapesCommand &) = delete;

  // Whether there is something on it to convert, ready or not.
  static bool isFor(const PhSceneNode &node);

  void execute() override;
  void undo() override;
  std::string name() const override { return "Convert to Shapes"; }
  std::string whyNot() const override { return _whyNot; }

  // What of it is another then, a sentence each; none where nothing is.
  const std::vector<std::string> &notes() const { return _notes; }

private:
  struct Source;
  static Source sourceOf(const PhLayer &layer);

  PhRef<PhSceneNode> _node;
  std::string _whyNot;
  std::vector<std::string> _notes;
  // What it had, and where among its components.
  std::vector<std::pair<std::shared_ptr<PhComponent>, size_t>> _before;
  std::vector<std::shared_ptr<PhComponent>> _after; // what it gets, if anything
  // The layers, here as long as they are not in the scene.
  std::vector<std::unique_ptr<PhSceneNode>> _made;
  std::vector<PhRef<PhSceneNode>> _madeRefs;
};
