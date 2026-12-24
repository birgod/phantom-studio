#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/prefab/PhPrefabRows.hpp"

#include <string>

class PhTableResource;

// A prefab of layers on this one, once for every row of a Table (PhPrefabRows).
// Where they are is up to a Layout beside it.
class PH_API PhReplicatorLayerComponent : public PhLayerComponent,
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
};
