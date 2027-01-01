#include "PhOpenVdbSmoke.hpp"

#include <core/PhSideBySide.hpp>
#include <os/PhFile.hpp>
#include <os/PhFilePath.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <exception>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <vector>

#include <openvdb/io/Archive.h>
#include <openvdb/openvdb.h>

namespace {

using Size = std::array<uint32_t, 3>;
using Block = PhSmokeRecord::Block;
constexpr uint32_t kSide = 8;
// Less than that is nothing, as a record has it (PhSmokeRecord).
constexpr float kLeast = 5e-4f;
// How far off white it takes to have a colour, and where that can be told.
constexpr float kTinted = 0.01f;
constexpr float kThick = 0.01f;

static_assert(openvdb::FloatTree::LeafNodeType::DIM == kSide,
              "a block is a leaf");

// From whole numbers, which are the middles of cells, to the scene.
openvdb::math::Transform::Ptr placeOf(const Size &cells, float cell,
                                      const openvdb::Vec3d &corner,
                                      const PhMatrix4f &world) {
  // OpenVDB's points are rows.
  openvdb::Mat4d matrix = openvdb::Mat4d::identity();
  const Eigen::Matrix4d to = world.toEigen().cast<double>();
  Eigen::Matrix4d own = Eigen::Matrix4d::Identity();
  for (int i = 0; i < 3; ++i) {
    own(i, i) = double(cell);
    own(i, 3) = corner[i] + 0.5 * double(cell);
  }
  const Eigen::Matrix4d all = to * own;
  for (int row = 0; row < 3; ++row)
    for (int column = 0; column < 4; ++column)
      matrix[column][row] = all(row, column);
  return openvdb::math::Transform::createLinearTransform(matrix);
}

// What `make` has of each block, made side by side and hung in one tree.
template <typename Grid, typename Make>
typename Grid::Ptr gridOf(const char *name, const Size &cells, Make make) {
  using Leaf = typename Grid::TreeType::LeafNodeType;
  const auto grid = Grid::create();
  grid->setName(name);
  grid->setSaveFloatAsHalf(true);
  const Size blocks = {(cells[0] + kSide - 1) / kSide,
                       (cells[1] + kSide - 1) / kSide,
                       (cells[2] + kSide - 1) / kSide};
  std::vector<std::vector<std::unique_ptr<Leaf>>> layers(blocks[2]);
  phSideBySide(blocks[2], [&](size_t z) {
    for (uint32_t y = 0; y < blocks[1]; ++y)
      for (uint32_t x = 0; x < blocks[0]; ++x) {
        const Size block = {x, y, uint32_t(z)};
        const openvdb::Coord from(int(x * kSide), int(y * kSide),
                                  int(z * kSide));
        auto leaf = std::make_unique<Leaf>(from);
        make(block, [&](uint32_t cell, const auto &value) {
          const Size in = {cell % kSide, cell / kSide % kSide,
                           cell / (kSide * kSide)};
          // A block may go on past the last cell.
          if (from.x() + in[0] < cells[0] && from.y() + in[1] < cells[1] &&
              from.z() + in[2] < cells[2])
            leaf->setValueOn(from.offsetBy(int(in[0]), int(in[1]), int(in[2])),
                             value);
        });
        if (!leaf->isEmpty())
          layers[z].push_back(std::move(leaf));
      }
  });
  for (auto &layer : layers)
    for (auto &leaf : layer)
      grid->tree().addLeaf(leaf.release());
  return grid;
}

// As io::File writes, which does not notice a disk that is full: half a file
// would pass for all of it.
class Archive : public openvdb::io::Archive {
public:
  void writeTo(const std::string &path, const openvdb::GridPtrVec &grids,
               const openvdb::MetaMap &notes) const {
    std::ofstream out(PhFilePath::fromUtf8(path),
                      std::ios::binary | std::ios::trunc);
    if (out)
      write(out, grids, true, notes);
    out.close();
    if (!out)
      throw std::runtime_error("there is no room, or no right to write there");
  }
};

bool isWhole(float value) { return std::isfinite(value) && value > 0.0f; }

openvdb::GridPtrVec gridsOf(const PhSmokeRecord::Cells &smoke,
                            const PhMatrix4f &world) {
  const auto &grid = smoke.grid;
  const float cell = grid.flowCell / float(std::max(grid.ratio, 1u));
  const PhVector3f size = grid.size();
  const openvdb::Vec3d corner(-0.5 * size.x(), -0.5 * size.y(),
                              -0.5 * size.z());
  std::atomic<bool> isTinted{false};
  const auto density = gridOf<openvdb::FloatGrid>(
      "density", grid.smoke, [&](const Size &at, const auto &set) {
        Block cells{};
        if (!smoke.smoke(at, cells))
          return;
        for (uint32_t i = 0; i < cells.size(); ++i) {
          const float much = cells[i][3];
          if (!isWhole(much) || much < kLeast)
            continue;
          set(i, much);
          for (size_t k = 0; k < 3 && much > kThick; ++k)
            if (std::abs(cells[i][k] / much - 1.0f) > kTinted)
              isTinted = true;
        }
      });
  density->setGridClass(openvdb::GRID_FOG_VOLUME);
  density->setTransform(placeOf(grid.smoke, cell, corner, world));
  openvdb::GridPtrVec all{density};

  if (isTinted) {
    const auto color = gridOf<openvdb::Vec3SGrid>(
        "Cd", grid.smoke, [&](const Size &at, const auto &set) {
          Block cells{};
          if (!smoke.smoke(at, cells))
            return;
          std::array<float, 4> sum{};
          for (const auto &each : cells)
            for (size_t k = 0; k < 4; ++k)
              sum[k] += isWhole(each[k]) ? each[k] : 0.0f;
          if (!(sum[3] > 0.0f))
            return;
          const auto of = [](const std::array<float, 4> &c) {
            return openvdb::Vec3f(c[0] / c[3], c[1] / c[3], c[2] / c[3]);
          };
          // All of the block has one: black beside the smoke would show at its
          // edge, where what reads it blends from cell to cell.
          const openvdb::Vec3f mean = of(sum);
          for (uint32_t i = 0; i < cells.size(); ++i) {
            const openvdb::Vec3f own =
                isWhole(cells[i][3]) && cells[i][3] >= kLeast ? of(cells[i])
                                                              : mean;
            set(i, own.isFinite() ? own : mean);
          }
        });
    color->setVectorType(openvdb::VEC_INVARIANT);
    color->setTransform(density->transform().copy());
    all.push_back(color);
  }

  const auto warmth = gridOf<openvdb::FloatGrid>(
      "temperature", grid.flow, [&](const Size &at, const auto &set) {
        Block cells{};
        if (!smoke.warmth(at, cells))
          return;
        for (uint32_t i = 0; i < cells.size(); ++i)
          if (isWhole(cells[i][3]) && cells[i][3] >= kLeast)
            set(i, cells[i][3]);
      });
  if (!warmth->empty()) {
    warmth->setGridClass(openvdb::GRID_FOG_VOLUME);
    warmth->setTransform(placeOf(grid.flow, grid.flowCell, corner, world));
    all.push_back(warmth);
  }
  return all;
}

} // namespace

bool phWriteSmokeVdb(const std::string &path, const PhSmokeRecord::Cells *smoke,
                     const PhMatrix4f &world, std::string &error) {
  const std::string made = path + ".part";
  try {
    openvdb::initialize();
    openvdb::GridPtrVec grids;
    if (smoke) {
      grids = gridsOf(*smoke, world);
    } else {
      const auto nothing = openvdb::FloatGrid::create();
      nothing->setName("density");
      nothing->setGridClass(openvdb::GRID_FOG_VOLUME);
      grids.push_back(nothing);
    }
    openvdb::MetaMap notes;
    notes.insertMeta("creator", openvdb::StringMetadata("Phantom Studio"));
    Archive().writeTo(made, grids, notes);
  } catch (const std::exception &thrown) {
    error = thrown.what();
  } catch (...) {
    error = "OpenVDB failed";
  }
  if (error.empty() && !PhFile::rename(made, path))
    error = "it could not be put in place";
  if (error.empty())
    return true;
  PhFile::remove(made);
  return false;
}
