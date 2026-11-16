#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>
#include <vector>

struct PhAgentToolState;

// A tool made of graph, for an Agent. Wire `agent` to an Agent's `agent`
// output; the agent sees a tool under this node's name, with its description
// and parameters. When it calls it, the arguments come out on the parameter
// ports and `called` fires; the graph does whatever it does, and a Tool Result
// wired to `call` answers. Without a Tool Result the call is answered as soon
// as it fires.
class PH_API PhAgentToolNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAgentToolNode();
  ~PhAgentToolNode() override;

  const std::string &description() const;
  void setDescription(const std::string &description);
  // One per line of the list: "name" or "name: what it is". Each is an output
  // port carrying that argument.
  const std::vector<std::string> &parameters() const;
  void setParameters(const std::vector<std::string> &parameters);
  double timeout() const; // seconds a call waits for its Tool Result
  void setTimeout(double seconds);

  // For the agent it is wired to, and for the Tool Result that answers it.
  std::shared_ptr<PhAgentToolState> state() const;
  // Puts the node's name, description and parameters in its state (graph
  // thread).
  void syncState();

  void process() override;

protected:
  void onStart() override;
  void onStop() override;
};

// Answers the Agent Tool wired to `call`: when `return` fires, `result` goes
// back to the agent as the tool's answer (an image goes as a picture).
class PH_API PhAgentToolResultNode : public PhGraphNode {
public:
  PhAgentToolResultNode();
  void process() override;
};
