#pragma once

#include "reflection/PhApi.hpp"

#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

class PhGraphRun;

// What the runs going on have to themselves (PhGraphInputNode::exclusive): a
// device two of them would otherwise drive at once, in whichever graphs they
// are. Any thread.
class PH_API PhGraphClaims {
private:
  struct Claim {
    std::weak_ptr<PhGraphRun> run;
    std::string holder;
  };
  std::mutex _mutex;
  // By asset id, the innermost run last: a run may use what the one it is in
  // has, one part of that at a time.
  std::map<std::string, std::vector<Claim>> _claims;
  // What an asset may be written as -- id, path, name -- to its id and name.
  std::map<std::string, std::pair<std::string, std::string>> _assets;

public:
  // Reads the project's assets again. The engine's thread: a run starts on its
  // scene's, where the asset server is not to be asked.
  void readAssets();
  // All of `assets` (ids, paths or names) for `run`, or none of them: returns
  // why not. `holder` is what people call the one taking them.
  std::string take(const std::vector<std::string> &assets,
                   const std::shared_ptr<PhGraphRun> &run,
                   const std::string &holder);
  void release(const std::shared_ptr<PhGraphRun> &run);
};
