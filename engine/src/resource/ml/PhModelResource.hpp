#pragma once

#include "ml/PhMlTypes.hpp"
#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <memory>
#include <string>
#include <vector>

class PhMlSession;

// Asset wrapper for a machine-learning model (ONNX / TorchScript / LightGBM /
// ...). Holds the model file path (asset source) plus reflected backend/device
// selection, and on load creates a resident PhMlSession through
// phCreateMlSession. The concrete framework lives in a plugin; this resource is
// backend-agnostic.
class PH_API PhModelResource : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhModelResource();
  ~PhModelResource() override;

  // Asset source (model file). Stored here; the session is made on load.
  bool loadSource(const std::string &path) override;
  // The model file, for a user that loads its own session (one that runs on
  // its own thread: a session is not run from two at once).
  const std::string &path() const;
  // A session of the caller's own, to run beside a scene on a worker thread:
  // a share of the cores, and no spinning while it waits (the editor and the
  // cameras need the rest). Null if the model does not load (no file, or no
  // backend for it).
  std::unique_ptr<PhMlSession> openWorkerSession() const;

  // Explicit backend name ("" = resolve by file extension / default) and
  // device.
  const std::string &backend() const;
  void setBackend(const std::string &backend);
  PhMlDevice device() const;
  void setDevice(PhMlDevice device);

  // Resident session and its I/O specs. Null / empty until loaded, which is
  // on a loading thread (making a session takes seconds). A reload or another
  // backend replaces the session; one taken here stays usable while held.
  std::shared_ptr<PhMlSession> session() const;
  std::vector<PhTensorSpec> inputSpecs() const;
  std::vector<PhTensorSpec> outputSpecs() const;

  // Human-readable I/O summaries for the property panel (read-only). Empty
  // until the model is loaded.
  std::string inputInfo() const;
  std::string outputInfo() const;

  // The names of a detector's classes, as written by hand (PhClassNames: one
  // a line, comma-separated, or a pasted JSON / YAML / labels file). Empty
  // leaves them to the model.
  const std::string &getClassNames() const;
  void setClassNames(const std::string &names);
  // The names to use: those written here, else those in a file beside the
  // model (classes.txt, <model>.names, ...); empty when neither has any --
  // then the model's own metadata, or COCO's, as PhObjectDetector decides.
  std::vector<std::string> classNameList() const;
  // What the classes are taken to be, for the panel: the names and where they
  // come from.
  std::string classesInfo() const;

  bool loadsInBackground() const override;
  // The session is let go while nothing runs the model, and made again when
  // something does.
  size_t contentBytes() const override;
  bool canReleaseContent() const override;

protected:
  void onLoad() override;
  void onUnload() override;
  void onReload() override;
  void onEdited() override;
};
