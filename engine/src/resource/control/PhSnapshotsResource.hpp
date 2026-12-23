#pragma once

#include "core/PhDiagnostic.hpp"
#include "math/PhTween.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "resource/PhResource.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class PhGraph;
class PhObject;

// The value as a file has it, and as writing it to the property takes it: a
// list of the numbers of a vector or a colour. Nothing for what cannot be kept
// so.
PH_API std::optional<PhVariant> phKeptValue(const PhVariant &value);

// The open scenes, as snapshots reach into them. An asset knows of none: what
// has them says how (scene/PhSceneSnapshots.cpp).
class PH_API PhSnapshotScenes {
public:
  struct Edit {
    std::string objectId;
    std::string property;
    // What it is to be, asked on the thread of the object's scene; nothing to
    // leave it.
    std::function<std::optional<PhVariant>(PhObject &)> value;
  };

  virtual ~PhSnapshotScenes() = default;

  // A property as a file has it: a choice by its name, an asset by its id.
  // `graph`: its own objects as they are, not as their scene last published
  // them.
  virtual std::optional<PhVariant> value(const std::string &objectId,
                                         const std::string &property,
                                         const PhGraph *graph) = 0;
  // With a label it is one thing to undo in each scene.
  virtual void edit(std::vector<Edit> edits, const std::string &undoLabel) = 0;
};

// The state of a show, kept under names and brought back: what the properties
// it remembers were when a snapshot was stored, whichever scenes they are in.
//
// What it remembers is a line each, named as in an expression:
//
//   @Lamp.intensity          a property of an object, or of its components
//   @Lamp.position.y         one of its numbers, the others left alone
//   @Show.brightness         a variable of a Variables asset
//   @Show                    all of them
//
// Recalled, everything goes there at once or over a time. What has nothing in
// between, a text or a choice, is there at once. Each scene moves what is its
// own, on its own thread and with its own frames.
//
// Any thread may call any of this.
class PH_API PhSnapshotsResource
    : public PhResource,
      public std::enable_shared_from_this<PhSnapshotsResource> {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSnapshotsResource();
  ~PhSnapshotsResource() override;

  // With the names the objects have now. An object no open scene has goes by
  // its id.
  std::vector<std::string> remembers() const;
  void setRemembers(const std::vector<std::string> &lines);
  // The same with ids, which stay when an object is renamed: what is saved.
  std::vector<std::string> items() const;
  void setItems(const std::vector<std::string> &items);
  // Remember one more; it is in no snapshot until the next that is stored.
  void remember(const std::string &objectId, const std::string &property);
  void forget(const std::string &objectId, const std::string &property);
  bool isRemembered(const std::string &objectId,
                    const std::string &property) const;

  // A list of {name, values}, in the order they were stored.
  PhVariant snapshots() const;
  void setSnapshots(const PhVariant &snapshots);
  std::vector<std::string> names() const;
  std::string nameOptions() const; // one a line, for a dropdown
  bool has(const std::string &name) const;

  // Keeps what everything it remembers is now, in place of a snapshot of that
  // name if there is one. What cannot be read is left out, and said in the
  // status. False when there is nothing.
  bool store(const std::string &name);
  // From a node of `graph`, whose own nodes are read as they are and not as
  // its scene last published them.
  bool storeFrom(const std::string &name, const PhGraph *graph);
  void remove(const std::string &name);
  void rename(const std::string &name, const std::string &to);

  // Throws std::invalid_argument for a name there is none of. While no scene
  // plays it is an edit, there at once and undone as one.
  void recall(const std::string &name, double seconds = 0.0,
              PhTweenEasing easing = PhTweenEasing::SmoothStep);
  // Between two of them, by their order: 0 is the first, 1.5 halfway from the
  // second to the third.
  void morph(double position);

  // For the property panel: the one its buttons are about.
  const std::string selected() const;
  void setSelected(const std::string &name);
  double fade() const;
  void setFade(double seconds);
  void storeSelected();
  void recallSelected();
  void removeSelected();

  PhDiagnostic status() const;

  static void setScenes(PhSnapshotScenes *scenes);
  // A scene starts, and stops, to play, and has been through a frame; its
  // objects are only asked for while something moves.
  static void sceneStarted();
  static void sceneStopped();
  static void step(const std::function<std::vector<PhObject *>()> &objects);
};
