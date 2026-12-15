#pragma once

#include "core/PhDiagnostic.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGroupNode.hpp"

#include <memory>
#include <string>

// What a For Each does with an item that failed.
enum class PhForEachOnError {
  // It fails too, at once, and says which item and why.
  Stop,
  // It goes on; the item's place in the results has {"error": why}.
  KeepError,
  // It goes on without the item.
  Drop,
};

// What is in it runs once for each element of a list, each time in nodes of its
// own, as a run of a graph per event does: no value of one item is seen by
// another, and one that fails is one that failed. On the thread of the graph it
// is in, some at a time.
//
// Inside, the input side has the item, its index and a pulse that starts it;
// the output side takes its result. Wired, "keep" leaves out of the results the
// items that do not reach it. The inputs a person adds are the same for every
// item, as they were at the start; an output added is a list, like the results.
class PH_API PhForEachNode : public PhGroupNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhForEachNode();
  ~PhForEachNode() override;

  // How many items go on at once.
  int parallel() const;
  void setParallel(int count);
  PhForEachOnError onError() const;
  void setOnError(PhForEachOnError what);
  // How many items are over, of those it has.
  int64_t finished() const;
  int64_t total() const;

  // Why it could not run as it is.
  PhDiagnostic status() const;

  bool runsApart() const override { return true; }
  bool isGoing() const override;
  void cancel() override;
  void process() override;
  bool needsGraphTick() const override;
  std::string failureMessage() const override;
  void rebindInterface() override;

protected:
  bool playsDriven() const override { return false; }
  void onStart() override;
  void onStop() override;

private:
  void ensurePins();
  void begin();
  void advance();
  void finish();
};
