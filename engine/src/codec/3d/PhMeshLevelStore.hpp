#pragma once

#include "core/PhMeshLevels.hpp"
#include "reflection/PhApi.hpp"

#include <optional>
#include <string>
#include <vector>

// The levels of meshes (phMakeMeshLevels) on this computer's disk, so that the
// seconds they take are taken once and not each time a project is opened. By
// what is in the mesh: another file with the same mesh has them too, and one
// that was changed has none.

// Under which those of `mesh` are kept.
PH_API std::string phMeshLevelsKey(const PhMesh3d &mesh);
// What was kept under it; nothing where nothing was, or not all of it is there.
PH_API std::optional<std::vector<PhMeshLevel>>
phReadMeshLevels(const std::string &key);
// Also that there are none. Those not read for longest go once there is much.
PH_API void phKeepMeshLevels(const std::string &key,
                             const std::vector<PhMeshLevel> &levels);
