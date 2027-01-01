#pragma once

#include "core/PhRef.hpp"
#include "math/PhExpression.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class PhObject;
struct PhLinkReceipt;

// A value for a property of another scene, which is set on that one's thread by
// whoever steps this one.
struct PH_API PhLinkEdit {
  std::string objectId;
  std::string key;
  PhExpressionValue value;
  std::shared_ptr<PhLinkReceipt> receipt;

  // Sets it, there. `object` is null when it is gone.
  void apply(PhObject *object) const;
};

// Works out the expressions (PhObjectExpressions) of the objects of one scene,
// or of one graph: once a step, each after those it reads. And keeps the two
// ends of each link the same, which goes on while nothing plays.
//
// Used on the thread those objects are touched on.
class PH_API PhExpressionRunner {
public:
  // The objects now there; asked only when some object has an expression.
  using Objects = std::function<std::vector<PhObject *>()>;

  PhExpressionRunner();
  ~PhExpressionRunner();

  // Playing starts: what is in the properties now is what was set by hand, and
  // time is 0.
  void start(const Objects &objects);
  // Works them out and puts them in the properties, `deltaTime` later.
  void step(const Objects &objects, double deltaTime);
  // Works them out as they are at the start, and changes no property but those
  // linked to another: what the editor shows while nothing plays.
  void preview(const Objects &objects);
  // Works them out as they are at the start, and puts them in the properties
  // although nothing plays: for objects that are made from something else and
  // saved nowhere. One that is none of them any longer has what was set by hand
  // back. Whether any property is another now.
  bool show(const Objects &objects);
  // Brings together what is linked, and nothing else: between steps, after an
  // edit. With `ifOthersChanged` only when a scene that one of the links leads
  // to has published something since. Whether any property was set.
  bool settle(const Objects &objects, bool ifOthersChanged = false);
  // Playing stops, or what is shown is not to be: what was set by hand is back.
  void stop();

  // What linked properties of other scenes are to be set to.
  std::vector<PhLinkEdit> takeEdits();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
