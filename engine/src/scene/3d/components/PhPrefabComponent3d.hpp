#pragma once

#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"
#include "scene/prefab/PhPrefabUse.hpp"

#include <string>
#include <vector>

// A prefab of 3D nodes under this one (PhPrefabUse).
class PH_API PhPrefabComponent3d : public PhComponent3d, public PhPrefabHolder {
public:
  std::string prefab() const;
  void setPrefab(const std::string &path);
  PhVariant values() const;
  void setValues(const PhVariant &values);
  PhVariant parameters() const;
  PhDiagnostic status() const;

  bool isEditing() const;
  void setEditing(bool editing);
  std::vector<std::string> controls() const;
  void setControls(const std::vector<std::string> &lines);
  std::string contentId() const;
  void setContentId(const std::string &id);
  std::vector<std::string> exposed() const;
  void setExposed(const std::vector<std::string> &lines);
  bool isExposed(const std::string &objectId,
                 const std::string &property) const;
  void expose(const std::string &objectId, const std::string &property);
  void unexpose(const std::string &objectId, const std::string &property);
  bool savePrefab();

  PhPrefabUse &prefabUse() override;
  void settle(PhSceneNode &content) override;
  void tell(const char *property) override;

  void onLoad() override;
  void onStop() override;

protected:
  void onOwnerChanged() override;

private:
  PhPrefabUse _use{*this};
};
