#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

// Makes the bytes a receiver expects (PhBinaryFormat), for UDP Send, TCP,
// Serial Write or Shared Memory Write to carry as they are:
//
//   <i{count} [f{x} f{z} f{radius} i{zone}]
//
// [ ] goes once for each object of `frame` (named as an object's value:
// phTrackedObjectValue), or, with no frame, for each row of `rows` ({0}, {1}
// ... its columns). Outside them: {count} the rows, {sequence} and {time} (the
// frame's, seconds), {a} {b} {c} {d} and {text} the inputs of those names;
// {index} is the row's own.
//
// It packs whenever an input changes; with something wired into `pack`, only
// when that fires -- a Tick there sends at a steady rate, with nothing to send
// as well as with something.
class PH_API PhPackBinaryNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPackBinaryNode();
  ~PhPackBinaryNode() override;

  const std::string &getFormat() const;
  void setFormat(const std::string &format);

  void onStart() override;
  void process() override;
};
