#pragma once

#include "PhApi.hpp"
#include <string>
#include <vector>

class PhObject;
class PhScene;

struct PH_API PhSceneObjectSnapshotEntry {
  std::string id;
  std::string name;
  std::string typeName;
  std::vector<std::string> editableProperties;
};

struct PH_API PhSceneObjectSnapshot {
  std::vector<PhSceneObjectSnapshotEntry> objects;
};

PH_API PhSceneObjectSnapshotEntry snapshotSceneObject(const PhObject &object);
PH_API PhSceneObjectSnapshot snapshotSceneObjects(const PhScene &scene);
