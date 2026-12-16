#pragma once

#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphScene.hpp"
#include "serialization/PhArchive.hpp"

#include <functional>
#include <memory>
#include <string>
#include <unordered_map>

class PhGraphRun;

// The nodes of one run: made from what a file or a For Each has, under ids of
// their own -- the registry finds an object by its id, and the same graph may
// be open in the editor and running many times over -- and gone with it.
// Stepped on the thread that made it.
class PH_API PhGraphInstance {
private:
  PhGraphScene _scene;
  std::shared_ptr<PhGraphRun> _run;
  std::unordered_map<std::string, std::string> _ids; // the file's -> its own
  bool _ending = false;

public:
  PhGraphInstance(PhArchive graph, const std::string &name,
                  std::shared_ptr<PhGraphRun> run);
  ~PhGraphInstance();

  PhGraphInstance(const PhGraphInstance &) = delete;
  PhGraphInstance &operator=(const PhGraphInstance &) = delete;

  PhGraphScene &scene() { return _scene; }
  PhGraphRun &run() { return *_run; }
  // What it calls each node of the file, by what the file calls it.
  const std::unordered_map<std::string, std::string> &ids() const {
    return _ids;
  }
  // The node the file calls `id`; null when there is none.
  PhGraphNode *node(const std::string &id) const;
  // What it calls what the file calls `id`.
  std::string ownId(const std::string &id) const;
  // What the file calls the node `ownId` is, or is inside of: of a part, the
  // file knows only the node that is the part.
  std::string fileId(const std::string &ownId) const;

  // Starts its nodes, and runs them once, so those that work out a value have
  // one before the event.
  void open();
  // The event, `node`'s: `fire` has it happen.
  void begin(const PhGraphNode &node, const std::function<void()> &fire);
  // One step; true once there is nothing left to do, it failed, or it was
  // ended and what was going on in it is over.
  bool step(double deltaTime);
  // Nothing new starts in it, and the Tasks going on in it clean up.
  void end();
};
