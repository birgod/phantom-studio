#pragma once

#include "common/PhEditorApi.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

class PhGraphModelResource;
class PhImage;
class PhLayerShaderPreview;
class PhMaterial3dPreview;

// What is on the pins of a shader graph's nodes, as pictures: nothing in such a
// graph is run, so each is a shader of its own that ends in that pin
// (PhShaderGraphCompiler::Preview), made again as the graph is edited. The
// shaders of pins an edit does not reach stay as they are.
class PH_EDITOR_API PhShaderNodePreviews {
public:
  struct Pin {
    std::string node;
    std::string port; // its id
  };

  PhShaderNodePreviews();
  ~PhShaderNodePreviews();

  // The asset the canvas is open on, a shader graph or a part of some; empty
  // for a graph that is neither.
  void setGraph(const std::string &assetId);
  // Those to show, one a node; what is not among them is let go of.
  void show(const std::vector<Pin> &pins);
  // Follows the graph and draws what changed, for as long as a frame can spare:
  // the rest is drawn the next time. Called every so often.
  void poll();
  // Null until there is one. The same until it is drawn again.
  std::shared_ptr<const PhImage> picture(const std::string &node) const;

private:
  struct Shown;
  void follow(Shown &shown);
  bool draw(Shown &shown);

  std::shared_ptr<PhGraphModelResource> _graph;
  std::string _assetId;
  uint64_t _version = 0;
  std::map<std::string, std::unique_ptr<Shown>> _shown;
  std::string _drawnLast;
  // A picture of numbers, and a ball where they go by the surface.
  std::unique_ptr<PhMaterial3dPreview> _flat;
  std::unique_ptr<PhMaterial3dPreview> _ball;
  std::unique_ptr<PhLayerShaderPreview> _layer;
};
