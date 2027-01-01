#pragma once

#include "common/PhEditorApi.hpp"
#include "timeline/PhKeyEdits.hpp"
#include "timeline/PhMotionSteps.hpp"
#include "timeline/PhShapeMotions.hpp"
#include <animation/PhTimeline.hpp>
#include <serialization/PhArchive.hpp>

#include <optional>
#include <string>
#include <vector>

class PhLayer;
class PhObject;

// What of a motion somebody made (PhOwnMotions) changes how a shape looks: its
// colours, its corners, its path and whatever else can be keyed of it but how
// it is drawn (PhShapeMotions), and what the modifiers beside it do; and of a
// text its colours, and all of each Text Outline beside it. It is put on
// another by what that is by itself: one that turns white and back turns white
// and back, whatever colour it has. A modifier it does not have it gets, and so
// it does a gradient for one that moves, and a text a shadow or an extrusion.
namespace PhShapeLooks {

using PhShapeMotions::ComponentOf;
using PhShapeMotions::Side;

struct Own {
  // As they were keyed, in seconds from its beginning, with tracks for the
  // Shape or the text, for each line, fill and modifier beside it. A target is
  // "shape", "text", "line", "fill", "outline" or what a modifier is, as
  // "trim", and a number from 0 on; a name says how those are to be taken:
  // "comes" where the shape is by itself as with the last keys. Where a trim
  // begins and ends are parts of what there is without the motion.
  PhTimeline keys;
  // Each modifier as it is without the motion, and so each Text Outline that is
  // a shadow or an extrusion. One of those that has no keys is only to be
  // there.
  struct Modifier {
    std::string target;
    PhArchive component;
  };
  std::vector<Modifier> modifiers;
  // How each with keys of its gradient is filled, for what is of one colour.
  struct Paint {
    std::string target;
    PhArchive component;
  };
  std::vector<Paint> paints;
  double after = 0.0; // how much later than the motion it is a part of
  double side = 0.0;  // the shorter one of the layer, which corners go by
  // Of its text, which Text Outlines go by; 0 where that is not known.
  double fontSize = 0.0;
};

// Whether a key of `path` is of that.
bool isLook(PhObject &object, const std::string &path);

// Of the keys that are: whether it makes no difference if they come to how the
// shape is by itself or start from it, and which it is most likely. Nothing
// where there are none.
PH_EDITOR_API std::optional<Side> sideOf(const PhTimeline &timeline,
                                         const PhKeyEdits::Keys &keys,
                                         const ComponentOf &componentOf);
// What those are, of one layer; each as is most likely where `comes` is not
// said. Nothing where nothing changes; but `still`, that layer, has the shadows
// and the extrusions of its text go with it that nothing of `timeline` moves.
std::optional<Own> made(const PhTimeline &timeline,
                        const PhKeyEdits::Keys &keys, std::optional<bool> comes,
                        const ComponentOf &componentOf,
                        const PhLayer *still = nullptr);
// Whether that one has any.
bool hasStill(const PhTimeline &timeline, const ComponentOf &componentOf,
              const PhLayer &still);

// The layers it would go on: the one that is, or that has, `object`, or else
// those under it.
std::vector<PhLayer *> layersFor(const Own &own, PhObject &object);
// Whether any of those has anything that is moved by it.
bool takes(const Own &own, PhObject &object);
// Whether those have all modifiers, shadows and extrusions it has without being
// given any.
bool hasAll(const Own &own, PhObject &object);
// Keys it on those of an object that are none of `done`, as
// PhShapeMotions::put does.
void put(PhTimeline &timeline, PhObject *owner, PhObject &object,
         const Own &own, double time, std::vector<PhLayer *> &done,
         PhKeyEdits::Keys &placed, PhMotionSteps::Making &making);

} // namespace PhShapeLooks
