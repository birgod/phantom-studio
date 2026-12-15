#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

// Goes on once a pulse has come on every input something is wired to: two
// requests sent off together, and what needs both answers. Then it waits for
// all of them again.
class PH_API PhWaitAllNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhWaitAllNode();
  ~PhWaitAllNode() override;

  // How many inputs it has, from "in1" on.
  int branches() const;
  void setBranches(int count);

  // Whether some came and some did not.
  bool isWaiting() const;
  // "Wait All waits for b (If: false)"; empty when it does not wait.
  std::string waitsFor() const;

  void process() override;

protected:
  void onStart() override;
};
