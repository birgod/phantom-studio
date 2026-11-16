#pragma once

#include <core/PhPointCloud.hpp>
#include <scene/graph/PhAsyncGraphNode.hpp>

#include <memory>
#include <string_view>

// A PCL node that takes a point cloud and works on a worker thread: run again
// whenever a new cloud comes in or a setting changes, with what came out shown
// until the next answer. Heavy algorithms (normals over a whole frame, a graph
// cut) take longer than a frame; the graph goes on meanwhile, and the next
// run takes the newest cloud.
class PhPclAsyncNode : public PhAsyncGraphNode {
public:
  PhPclAsyncNode();
  ~PhPclAsyncNode() override;

  bool prepareJob() final;
  void runJob() final;
  void publishResult() final;
  void onProcessTick() final;
  void onAsyncReset() override;

  // For the settings' setters, which are written where the type is
  // registered: a changed setting runs it again.
  void noteSetting(std::string_view name) { notifyPropertyChanged(name); }

protected:
  // Graph thread: take a copy of the settings and of any other input. False to
  // skip this cloud.
  virtual bool snapshot(const std::shared_ptr<const PhPointCloud> &cloud) = 0;
  // Graph thread: whether something other than the cloud and the settings
  // (another input, a pulse) asks for a run now.
  virtual bool wantsRun() { return false; }
  // Worker thread: touches only what snapshot() took and its own results.
  virtual void compute() = 0;
  // Graph thread, once a run is over: its results become the shown ones.
  virtual void adopt() = 0;
  // Graph thread, every frame: the shown results to the output ports.
  virtual void publish() = 0;
  // Graph thread: back to nothing.
  virtual void clear() {}

  // Milliseconds the last run took.
  double lastMilliseconds() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
