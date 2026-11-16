#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhAsyncGraphNode.hpp"

#include <memory>
#include <string>

class PhResource;

// One thing followed through pictures (PhBoxTracking.hpp). It starts from
// `box` -- a tensor of rows, x, y, width, height first (Detect People's
// people, Detect Faces' faces; `row` says which) -- when `start` pulses, or,
// with `autoStart`, from the first box while it follows nothing. `stop` lets
// it go.
//
// Out: `box` a row (x, y, width, height, score), `found`, `score` (-1 for a
// way that does not say), `image` the picture with the box; `started` when it
// starts, `lost` when it loses the thing, `done` after each picture.
class PH_API PhTrackBoxNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTrackBoxNode();
  ~PhTrackBoxNode() override;

  std::string getMethod() const;
  void setMethod(const std::string &method);
  PhRef<PhResource> getModel() const;
  void setModel(PhRef<PhResource> model);
  PhRef<PhResource> getSecondModel() const;
  void setSecondModel(PhRef<PhResource> model);
  PhRef<PhResource> getThirdModel() const;
  void setThirdModel(PhRef<PhResource> model);
  float getMinScore() const;
  void setMinScore(float score);
  int getRow() const;
  void setRow(int row);
  bool getAutoStart() const;
  void setAutoStart(bool on);

  bool methodNeedsModel() const;
  bool methodNeedsSecondModel() const;
  bool methodNeedsThirdModel() const;
  bool methodScores() const;
  std::string methodChoices() const;
  std::string modelChoices() const;

  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onAsyncReset() override;
};
