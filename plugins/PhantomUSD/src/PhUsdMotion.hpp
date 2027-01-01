#pragma once

#include "codec/3d/Ph3dCodec.hpp"
#include "PhUsdFrame.hpp"
#include "PhUsdGeometry.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <pxr/usd/usd/attribute.h>
#include <pxr/usd/usd/prim.h>
#include <pxr/usd/usd/stage.h>

// The faces of a prim that are of one material, where they move by themselves:
// its points go, or it has other faces as time goes.
class PhUsdMovingPart {
public:
  // `part` is the prim itself, for the faces none of its subsets has, or one of
  // those.
  PhUsdMovingPart(const pxr::UsdPrim &prim, const pxr::UsdPrim &part,
                  PhUsdLayout layout);

  // Whether there may be faces in it at one time and none at another.
  static bool comesAndGoes(const pxr::UsdPrim &prim, const pxr::UsdPrim &part);

  // When the file says anything of it, in the stage's time codes; fewer than
  // two when it stands still.
  std::vector<double> samples() const;
  // Has it go through these times, and gives it as it is at the first, which
  // may be with nothing there. False when that cannot be read.
  bool begin(std::vector<double> times, Ph3dDecodeMesh &out,
             std::string &error);
  const std::vector<double> &times() const { return _times; }
  // As it is at the `index`th of them. Any thread, several at once.
  bool moment(size_t index, const PhUsdFrame &frame, Ph3dDecodeMoment &out,
              std::string &error) const;

private:
  std::optional<pxr::VtIntArray> facesAt(const PhUsdGeometry &geometry,
                                         double time) const;
  bool isAsAtFirst(double time) const;

  pxr::UsdPrim _prim;
  PhUsdLayout _layout;
  // Of one subset, or of all there are.
  std::vector<pxr::UsdAttribute> _subsets;
  bool _isRest = false;
  PhUsdGeometry::Attributes _attributes;

  std::vector<double> _times;
  // What it was at the first of them: the values that may change, but for where
  // the points are, by their hashes, and where each vertex was taken from.
  std::vector<std::pair<pxr::UsdAttribute, size_t>> _first;
  std::vector<PhUsdCorner> _corners;
  size_t _count = 0; // of vertices
};

// An open stage, and what in it moves by itself. ⚠️ OpenUSD hands out a layer
// that is open already to whoever opens its file, however that has changed
// since: nobody may have one of these of a file that is to be read anew.
class PhUsdMotion {
public:
  // Of a file it is read from, as it is on the disk.
  struct File {
    std::filesystem::path path;
    std::filesystem::file_time_type written;
    std::uintmax_t size = 0;
    bool operator==(const File &) const = default;
  };
  static File fileAt(std::filesystem::path path);

  // `root` is the stage's own file as it was before it was opened, and `opened`
  // when that was.
  PhUsdMotion(pxr::UsdStageRefPtr stage, PhUsdFrame frame,
              std::map<std::string, PhUsdMovingPart> parts, File root,
              std::filesystem::file_time_type opened);

  // Whether a file it was read from is another by now.
  bool isStale() const;
  // By the key of the primitive; as Ph3dCodecInterface::decodeMoment.
  bool moment(const std::string &key, size_t index, Ph3dDecodeMoment &out,
              std::string &error) const;

private:
  pxr::UsdStageRefPtr _stage;
  PhUsdFrame _frame;
  std::map<std::string, PhUsdMovingPart> _parts;
  std::vector<File> _files;
  bool _isTorn = false; // one of them changed while it was read
};
