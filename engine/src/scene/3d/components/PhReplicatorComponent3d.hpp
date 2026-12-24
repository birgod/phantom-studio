#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/prefab/PhPrefabRows.hpp"

#include <string>

class PhTableResource;

// A prefab of 3D nodes under this one, once for every row of a Table
// (PhPrefabRows), each a step further than the one before.
class PH_API PhReplicatorComponent3d : public PhComponent3d,
                                       public PhPrefabRowsHolder {
public:
  std::string prefab() const;
  void setPrefab(const std::string &path);
  PhRef<PhTableResource> table() const;
  void setTable(PhRef<PhTableResource> table);
  std::string key() const;
  void setKey(const std::string &column);
  int limit() const;
  void setLimit(int limit);
  int count() const;
  std::string columnOptions() const;
  PhDiagnostic status() const;
  // From one row to the next.
  const PhVector3f &spacing() const;
  void setSpacing(const PhVector3f &spacing);

  PhPrefabRows &prefabRows() override;
  void settleRow(PhSceneNode &node, size_t row) override;
  void tell(const char *property) override;

  void onLoad() override;
  void onUpdateContent() override;
  bool hasLiveContent() const override;

protected:
  void onOwnerChanged() override;

private:
  PhPrefabRows _rows{*this};
  PhVector3f _spacing{1.0f, 0.0f, 0.0f};
};
