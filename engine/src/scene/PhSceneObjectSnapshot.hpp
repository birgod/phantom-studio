#pragma once

#include "PhApi.hpp"
#include <string>
#include <vector>

class PhObject;
class PhScene;

struct PH_API PhSceneObjectSnapshotEntry {
  std::string id;
  std::string parentId;
  std::string name;
  std::string objectKind;
  std::string typeName;
  std::string tag;
  std::vector<std::string> editableProperties;
  int siblingIndex = -1;
  bool active = true;
  bool hiddenInHierarchy = false;
};

struct PH_API PhSceneObjectSnapshot {
  std::vector<PhSceneObjectSnapshotEntry> objects;
};

PH_API PhSceneObjectSnapshotEntry snapshotSceneObject(const PhObject &object);
PH_API PhSceneObjectSnapshot snapshotSceneObjects(const PhScene &scene);
