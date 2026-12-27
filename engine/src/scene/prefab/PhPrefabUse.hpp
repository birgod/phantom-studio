#pragma once

#include "core/PhDiagnostic.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <memory>
#include <string>
#include <vector>

class PhComponent;
class PhObject;
class PhScene;
class PhSceneNode;

// A prefab of the project used on a node: what PhPrefabLayerComponent and
// PhPrefabComponent3d are made of, whatever the kind of the node.
//
// What it shows is made from the prefab's file, under the node, and made again
// when that changes. It is not saved with the scene, and nobody picks or edits
// it there (PhNodeFlag::OfPrefab); what may differ from one use to another is
// what the prefab lets out by a name, its controls:
//
//   title = @[id].text: what stands in large letters
//
// To change the prefab itself one of its uses is edited (setEditing): what it
// shows is then nodes as any, saved with the scene until the prefab is written
// from them (save) or they are given up.
//
// On the thread of the scene.
class PH_API PhPrefabUse {
public:
  explicit PhPrefabUse(PhComponent &owner);
  ~PhPrefabUse();
  PhPrefabUse(const PhPrefabUse &) = delete;
  PhPrefabUse &operator=(const PhPrefabUse &) = delete;

  // The prefab's file, as the project names it.
  const std::string &path() const;
  void setPath(const std::string &path);
  // What differs here, by the controls' names. A vector or a colour is a list
  // of its numbers.
  PhVariant values() const;
  void setValues(const PhVariant &values);
  // The controls there are: a list of {name, type, description, default}.
  PhVariant parameters() const;
  std::vector<std::string> controlNames() const;
  PhDiagnostic status() const;

  bool isEditing() const;
  void setEditing(bool editing);
  // While it is edited: the controls as above, and as a person reads and
  // writes them, "title = @Title.text".
  std::vector<std::string> controls() const;
  void setControls(const std::vector<std::string> &lines);
  std::vector<std::string> shownControls() const;
  void setShownControls(const std::vector<std::string> &lines);
  // Lets out a property of something in it, and takes that back. It has to be
  // one that is written as a number, several, text or something's name.
  static bool canLetOut(PhObject &object, const std::string &property);
  bool isLetOut(const std::string &objectId, const std::string &property) const;
  void letOut(const std::string &objectId, const std::string &property);
  void keepIn(const std::string &objectId, const std::string &property);
  // Writes the prefab from what is there, and is a use of it as any again.
  // False, and still edited, when it cannot be written.
  bool save();

  // What it shows; null for none. While edited its id is saved, for it to be
  // found again among the node's children.
  PhSceneNode *content() const;
  const std::string &contentId() const;
  void setContentId(const std::string &id);

  // Makes what it shows where it is not there or not as the prefab is now.
  void prepare();
  // The scene stopped: what it shows is made anew by the next prepare().
  void renew();
  // The component was taken off its node, and what it shows goes with it.
  void left();
  // Before that, for the nodes to stay as they are, the scene's own from here
  // on; and back, once it is on again.
  void letGo();
  void takeBack();

  // The one of a component; null for any other.
  static PhPrefabUse *of(PhComponent &component);
  // The one whose content `node` is in, the innermost; null for none.
  static PhPrefabUse *around(const PhSceneNode &node);
  // Marks a node and those under it as made for something that is used, or
  // makes them nodes as any. What a prefab in it made, rows of one, or a model,
  // stays theirs.
  static void mark(PhSceneNode &node, bool made);
  // Whether the node is under a use of that prefab, which another one there
  // would never end.
  static bool isInside(const PhSceneNode &node, const std::string &path);
  // Every one in the scene is brought up to date, and every other thing whose
  // nodes are made from something outside it (PhPartHolder).
  static void refreshAll(PhScene &scene);
  // Makes `node`, an empty one, a use of the prefab, placed as the prefab is,
  // with these values. False when there is no such prefab, or not for this kind
  // of node.
  static bool place(PhSceneNode &node, const std::string &path,
                    const PhVariant &values = {});
  // Puts the node where the prefab was as it was first saved.
  static void pose(PhSceneNode &node, const std::string &path);
  // Writes `node` as a prefab: to `path`, or beside it under a name still free
  // where the one there lets something out, or is used in the node itself.
  // The path it went to; empty when it could not be written.
  static std::string saveAs(const PhSceneNode &node, const std::string &path);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

// What a component that holds one is, to whoever looks for it.
class PH_API PhPrefabHolder {
public:
  virtual ~PhPrefabHolder() = default;
  virtual PhPrefabUse &prefabUse() = 0;
  // Puts what the prefab is made of where the node itself is.
  virtual void settle(PhSceneNode &content) = 0;
  // One of its properties is another now.
  virtual void tell(const char *property) = 0;
};
