#pragma once

#include "core/PhVectorPath.hpp"
#include "core/PhVectorPicture.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <optional>
#include <string>
#include <vector>

// A drawing as it was made: its curves, and what is grouped, named, cut out and
// masked. What draws or changes it goes by this; a PhVectorPicture is what it
// comes to. In its own units from the top-left, X to the right and Y down.
class PH_API PhVectorDocument {
public:
  // A gradient is in the places of what is painted.
  struct Paint : PhVectorPaint {
    // Radial: where the colours start from, if that is not the origin. In the
    // gradient's places, where they end at 1 from the origin.
    PhVector2f focal{0.0f, 0.0f};
    float focalRadius = 0.0f;
  };

  // Of all there is, only what is in one of the parts, and in `also`.
  struct PH_API Clip {
    struct Part {
      PhVectorPath path;
      PhVectorTransform transform = PhVectorTransforms::kIdentity;
      PhOutlines::Rule rule = PhOutlines::Rule::NonZero;
      std::shared_ptr<const Clip> clip;
    };
    std::vector<Part> parts;
    std::shared_ptr<const Clip> also;

    // As PhOutlines::enclosed() gives them. None where nothing is left.
    std::vector<PhOutlines::Outline> outlines(const PhVectorTransform &m,
                                              float tolerance) const;
    size_t pointCount() const;
  };

  struct Node;
  // How much is left of what it is on, by what is drawn in it: by how light
  // and opaque that is, or by its opacity alone.
  struct Mask {
    std::shared_ptr<const Node> content;
    bool byOpacity = false;
  };

  // A shape, or a group of others: one that has `children` has no path. All it
  // has but its opacity is in its own places, which `transform` takes to those
  // of what it is in. It is blurred, cut, masked and faded, in this order.
  struct PH_API Node {
    std::string name;
    PhVectorTransform transform = PhVectorTransforms::kIdentity;
    float opacity = 1.0f;        // of all of it as one
    PhVector2f blur{0.0f, 0.0f}; // how far, as the sigma of a Gaussian one
    std::shared_ptr<const Clip> clip;
    std::shared_ptr<const Mask> mask;

    std::vector<Node> children; // each over the ones before

    PhVectorPath path;
    PhOutlines::Rule rule = PhOutlines::Rule::NonZero;
    std::optional<Paint> fill;
    std::optional<Paint> stroke; // over the fill
    PhVectorPen pen;

    // Of its paths, in the places `m` takes its own ones to.
    std::optional<PhVectorPath::Bounds>
    bounds(const PhVectorTransform &m) const;
  };

  PhVector2f size{0.0f, 0.0f};
  Node root;

  // What it looks like, as shapes that lie over one another and as large as the
  // page. ⚠️ Without its masks and blurs, and with each shape of a faded group
  // faded alone: shapes cannot say any of that. PhVectorDocument2d draws it as
  // it is.
  PhVectorPicture picture() const;
  // Whether that is all there is to see: nothing is masked, blurred or faded as
  // one, and no gradient starts off its middle.
  bool isAllInPicture() const;
};
