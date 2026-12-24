#pragma once

#include "core/PhRef.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

class PhCueGridResource;

// Plays a Cue Grid while the graph plays (PhCueGridPlayer): `launch` starts
// the row that `row` says, by its name or its number, and with `track` said as
// well, only the cell of that one. What is pressed on the grid itself, in the
// editor or on a canvas, starts here too.
//
// `started` comes with every row that begins, also one that another brought on
// by itself.
class PH_API PhCueGridNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCueGridNode();
  ~PhCueGridNode() override;

  PhRef<PhCueGridResource> grid() const;
  void setGrid(PhRef<PhCueGridResource> grid);

  void process() override;
  bool needsGraphTick() const override;
  std::string failureMessage() const override;

protected:
  void onStart() override;
  void onStop() override;
};

// Hears a Cue Grid that is played anywhere: fires as the row `row` says begins,
// or any when it is empty.
class PH_API PhCueGridRowNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhCueGridRowNode();
  ~PhCueGridRowNode() override;

  PhRef<PhCueGridResource> grid() const;
  void setGrid(PhRef<PhCueGridResource> grid);
  const std::string &row() const;
  void setRow(const std::string &name);
  std::string rowOptions() const;

  void process() override;
  bool needsGraphTick() const override;

protected:
  void onStart() override;
};
