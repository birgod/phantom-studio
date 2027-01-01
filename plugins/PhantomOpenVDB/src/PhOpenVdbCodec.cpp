#include "PhOpenVdbCodec.hpp"

#include <core/PhSideBySide.hpp>
#include <reflection/PhReflection.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <exception>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

#include <openvdb/openvdb.h>
#include <openvdb/tools/Dense.h>
#include <openvdb/tools/Interpolation.h>
#include <openvdb/tools/LevelSetUtil.h>

namespace {

using Kind = PhVolumeContents::Channel::Kind;
constexpr int kSide = static_cast<int>(PhVolumeCells::BlockSide);
// How far off whole cells of the file's the wanted ones may be and count as
// them, in cells.
constexpr double kNear = 0.02;
// Cells of the file's along a wanted one that are added up. Past that some of
// them are looked at.
constexpr int kMostSummed = 32;

std::optional<Kind> kindOf(const openvdb::GridBase &grid) {
  using namespace openvdb;
  if (grid.isType<FloatGrid>() || grid.isType<DoubleGrid>())
    return grid.getGridClass() == GRID_LEVEL_SET ? Kind::Shape : Kind::Number;
  if (grid.isType<Int32Grid>() || grid.isType<Int64Grid>() ||
      grid.isType<BoolGrid>() || grid.isType<MaskGrid>())
    return Kind::Number;
  if (grid.isType<Vec3SGrid>() || grid.isType<Vec3DGrid>())
    return Kind::Color;
  return std::nullopt;
}

// Of a grid's, whose cells lie round whole numbers.
PhAABB boxOf(const openvdb::CoordBBox &cells,
             const openvdb::math::Transform &transform) {
  PhAABB box;
  if (cells.empty())
    return box;
  const openvdb::BBoxd edges(cells.min().asVec3d() - openvdb::Vec3d(0.5),
                             cells.max().asVec3d() + openvdb::Vec3d(0.5));
  const openvdb::BBoxd world = transform.indexToWorld(edges);
  box.expand(PhVector3f(float(world.min().x()), float(world.min().y()),
                        float(world.min().z())));
  box.expand(PhVector3f(float(world.max().x()), float(world.max().y()),
                        float(world.max().z())));
  return box;
}

// What the file says of itself goes with the grid's own numbers: nothing of
// the grid has been read.
std::optional<openvdb::CoordBBox> writtenBox(const openvdb::GridBase &grid) {
  using Point = openvdb::Vec3IMetadata;
  const auto low =
      grid.getMetadata<Point>(openvdb::GridBase::META_FILE_BBOX_MIN);
  const auto high =
      grid.getMetadata<Point>(openvdb::GridBase::META_FILE_BBOX_MAX);
  if (!low || !high)
    return std::nullopt;
  return openvdb::CoordBBox(openvdb::Coord(low->value()),
                            openvdb::Coord(high->value()));
}

// "blender/…", "Houdini 20.5/GEO_VDBTranslator"
std::string writerOf(const openvdb::MetaMap &notes) {
  for (const char *key : {"creator", "file_creator", "software"})
    if (const auto said = notes.getMetadata<openvdb::StringMetadata>(key))
      return said->value();
  for (auto it = notes.beginMeta(); it != notes.endMeta(); ++it)
    if (it->first.starts_with("blender"))
      return "blender";
  return {};
}

// ── Cells ────────────────────────────────────────────────────────────────────

float positive(float value) {
  return std::isfinite(value) && value > 0.0f ? value : 0.0f;
}

// What one wanted cell takes of some of the file's.
struct NumberSum {
  using Value = float;
  float sum = 0.0f;
  int count = 0;
  void add(float value) {
    sum += positive(value);
    ++count;
  }
  float mean() const { return count ? sum / float(count) : 0.0f; }
};
// Of the colours only where there are any: what has none is not black.
struct ColorSum {
  using Value = PhVector3f;
  openvdb::Vec3f sum{0.0f, 0.0f, 0.0f};
  int count = 0;
  void add(const openvdb::Vec3f &value) {
    const openvdb::Vec3f held(positive(value.x()), positive(value.y()),
                              positive(value.z()));
    sum += held;
    count += held.isZero() ? 0 : 1;
  }
  PhVector3f mean() const {
    const float share = count ? 1.0f / float(count) : 0.0f;
    return {sum.x() * share, sum.y() * share, sum.z() * share};
  }
};
bool isNothing(float value) { return value == 0.0f; }
bool isNothing(const PhVector3f &value) { return value == PhVector3f::Zero(); }

// Where the wanted cells are in a grid's own numbers: where the first begins
// and how many of the grid's each has. Nothing when it takes sampling.
struct Steps {
  openvdb::Coord first;
  int each = 1;
};
std::optional<Steps> stepsOf(const openvdb::math::Transform &transform,
                             const PhVolumeRequest &request) {
  const openvdb::Vec3d corner(request.corner.x(), request.corner.y(),
                              request.corner.z());
  const auto at = [&](const openvdb::Vec3d &world) {
    return transform.worldToIndex(world) + openvdb::Vec3d(0.5);
  };
  const openvdb::Vec3d from = at(corner);
  Steps steps;
  steps.first = openvdb::Coord::round(from);
  const std::array<double, 3> off = {from.x() - steps.first.x(),
                                     from.y() - steps.first.y(),
                                     from.z() - steps.first.z()};
  for (int axis = 0; axis < 3; ++axis) {
    // Over all of them: what is off a little for each may be far off at the
    // end.
    const double cells = double(request.blocks[size_t(axis)]) * kSide;
    openvdb::Vec3d end = corner;
    end[axis] += cells * request.cellSize;
    const openvdb::Vec3d along = at(end) - from;
    const double each = std::round(along[axis] / cells);
    if (axis == 0)
      steps.each = int(std::clamp(each, 0.0, 1e6));
    if (each < 1.0 || each != steps.each || std::abs(off[size_t(axis)]) > kNear)
      return std::nullopt;
    // A box of whole blocks goes on past what the cells were reckoned from.
    for (int other = 0; other < 3; ++other)
      if (std::abs(along[other] - (other == axis ? each * cells : 0.0)) > 0.25)
        return std::nullopt;
  }
  return steps.each <= kMostSummed ? std::optional(steps) : std::nullopt;
}

int down(int value, int by) {
  return value >= 0 ? value / by : -((by - 1 - value) / by);
}

template <typename Sum, typename Grid>
PhVolumeCells::Channel<typename Sum::Value>
cellsOf(const Grid &grid, const PhVolumeRequest &request) {
  using Value = typename Sum::Value;
  using Source = typename Grid::ValueType;
  const auto &tree = grid.tree();
  const auto &transform = grid.transform();
  const auto steps = stepsOf(transform, request);
  const std::array<int, 3> blocks = {
      int(request.blocks[0]), int(request.blocks[1]), int(request.blocks[2])};
  const size_t count =
      size_t(blocks[0]) * size_t(blocks[1]) * size_t(blocks[2]);

  // Which blocks anything of the grid is in.
  std::vector<uint8_t> isTouched(count, 0);
  const auto touch = [&](const openvdb::CoordBBox &cells) {
    std::array<int, 3> low{}, high{};
    if (steps) {
      const int side = steps->each * kSide;
      for (int i = 0; i < 3; ++i) {
        low[size_t(i)] = down(cells.min()[i] - steps->first[i], side);
        high[size_t(i)] = down(cells.max()[i] - steps->first[i], side);
      }
    } else {
      const PhAABB box = boxOf(cells, transform);
      const double side = double(request.cellSize) * kSide;
      // Sampling sees half a cell further.
      const double more = double(request.cellSize);
      for (int i = 0; i < 3; ++i) {
        const auto place = [&](double world) {
          return int(std::floor(
              std::clamp((world - request.corner[i]) / side, -1.0, 1e6)));
        };
        low[size_t(i)] = place(box.min[i] - more);
        high[size_t(i)] = place(box.max[i] + more);
      }
    }
    for (size_t i = 0; i < 3; ++i) {
      low[i] = std::max(low[i], 0);
      high[i] = std::min(high[i], blocks[i] - 1);
    }
    for (int z = low[2]; z <= high[2]; ++z)
      for (int y = low[1]; y <= high[1]; ++y)
        for (int x = low[0]; x <= high[0]; ++x)
          isTouched[(size_t(z) * size_t(blocks[1]) + size_t(y)) *
                        size_t(blocks[0]) +
                    size_t(x)] = 1;
  };
  for (auto leaf = tree.cbeginLeaf(); leaf; ++leaf)
    touch(leaf->getNodeBoundingBox());
  // And those that are all one value, which have no cells of their own.
  auto tile = tree.cbeginValueOn();
  tile.setMaxDepth(decltype(tile)::LEAF_DEPTH - 1);
  for (; tile; ++tile)
    touch(tile.getBoundingBox());

  PhVolumeCells::Channel<Value> out;
  std::vector<uint32_t> wanted;
  for (size_t i = 0; i < count; ++i)
    if (isTouched[i])
      wanted.push_back(uint32_t(i));
  if (wanted.empty())
    return out;
  out.blocks.resize(wanted.size());
  std::vector<uint8_t> isEmpty(wanted.size(), 1);

  const auto fill = [&](size_t slot) {
    const int number = int(wanted[slot]);
    const openvdb::Coord block(number % blocks[0],
                               number / blocks[0] % blocks[1],
                               number / blocks[0] / blocks[1]);
    auto &cells = out.blocks[slot];
    const auto put = [&](int x, int y, int z, const Value &value) {
      cells[size_t(x + kSide * (y + kSide * z))] = value;
      if (!isNothing(value))
        isEmpty[slot] = 0;
    };
    if (steps) {
      // All of the file's cells that are in the block, then what each of its
      // own has of them.
      const int each = steps->each;
      const int side = each * kSide;
      const openvdb::Coord low(steps->first.x() + block.x() * side,
                               steps->first.y() + block.y() * side,
                               steps->first.z() + block.z() * side);
      using Dense = openvdb::tools::Dense<Source, openvdb::tools::LayoutXYZ>;
      Dense dense(openvdb::CoordBBox(low, low.offsetBy(side - 1)));
      openvdb::tools::copyToDense(tree, dense, true);
      const Source *values = dense.data();
      for (int z = 0; z < kSide; ++z)
        for (int y = 0; y < kSide; ++y)
          for (int x = 0; x < kSide; ++x) {
            Sum sum;
            for (int k = 0; k < each; ++k)
              for (int j = 0; j < each; ++j) {
                const Source *row =
                    values + size_t(x * each) +
                    size_t(side) * (size_t(y * each + j) +
                                    size_t(side) * size_t(z * each + k));
                for (int i = 0; i < each; ++i)
                  sum.add(row[i]);
              }
            put(x, y, z, sum.mean());
          }
      return;
    }
    auto accessor = grid.getConstAccessor();
    const openvdb::Vec3d voxel = transform.voxelSize();
    const double finest =
        std::max(std::min({voxel.x(), voxel.y(), voxel.z()}), 1e-9);
    const int looks =
        std::clamp(int(std::round(request.cellSize / finest)), 1, 4);
    for (int z = 0; z < kSide; ++z)
      for (int y = 0; y < kSide; ++y)
        for (int x = 0; x < kSide; ++x) {
          Sum sum;
          for (int k = 0; k < looks; ++k)
            for (int j = 0; j < looks; ++j)
              for (int i = 0; i < looks; ++i) {
                const auto place = [&](int axis, int cell, int look) {
                  return double(request.corner[axis]) +
                         (double(block[axis]) * kSide + cell +
                          (look + 0.5) / looks) *
                             request.cellSize;
                };
                const openvdb::Vec3d at = transform.worldToIndex(openvdb::Vec3d(
                    place(0, x, i), place(1, y, j), place(2, z, k)));
                Source value{};
                openvdb::tools::BoxSampler::sample(accessor, at, value);
                sum.add(value);
              }
          put(x, y, z, sum.mean());
        }
  };
  // A thread for each would take longer to begin than most are to fill.
  constexpr size_t kTogether = 64;
  phSideBySide((wanted.size() + kTogether - 1) / kTogether, [&](size_t part) {
    const size_t end = std::min((part + 1) * kTogether, wanted.size());
    for (size_t slot = part * kTogether; slot < end; ++slot)
      fill(slot);
  });

  out.at.assign(count, 0);
  size_t kept = 0;
  for (size_t slot = 0; slot < wanted.size(); ++slot) {
    if (isEmpty[slot])
      continue;
    if (kept != slot)
      out.blocks[kept] = out.blocks[slot];
    out.at[wanted[slot]] = uint32_t(++kept);
  }
  out.blocks.resize(kept);
  return out;
}

// ── Grids ────────────────────────────────────────────────────────────────────

// The same cells in another kind of number.
template <typename To, typename From>
typename To::Ptr as(const openvdb::GridBase &grid) {
  const auto &from = static_cast<const From &>(grid);
  typename To::Ptr made;
  if constexpr (std::is_same_v<typename From::ValueType, bool> ||
                std::is_same_v<From, openvdb::MaskGrid>) {
    made = To::create(std::make_shared<typename To::TreeType>(
        from.tree(), 0.0f, 1.0f, openvdb::TopologyCopy()));
    // There, and not so: a bool may be there and false.
    if constexpr (std::is_same_v<From, openvdb::BoolGrid>)
      for (auto it = from.cbeginValueOn(); it; ++it)
        if (!*it)
          made->tree().addTile(it.getLevel(), it.getCoord(), 0.0f, false);
  } else {
    made = To::create(std::make_shared<typename To::TreeType>(from.tree()));
  }
  made->setTransform(from.transform().copy());
  made->setGridClass(from.getGridClass());
  return made;
}

openvdb::FloatGrid::Ptr numbersOf(const openvdb::GridBase::Ptr &grid) {
  using namespace openvdb;
  FloatGrid::Ptr numbers;
  if (grid->isType<FloatGrid>())
    numbers = gridPtrCast<FloatGrid>(grid);
  else if (grid->isType<DoubleGrid>())
    numbers = as<FloatGrid, DoubleGrid>(*grid);
  else if (grid->isType<Int32Grid>())
    numbers = as<FloatGrid, Int32Grid>(*grid);
  else if (grid->isType<Int64Grid>())
    numbers = as<FloatGrid, Int64Grid>(*grid);
  else if (grid->isType<BoolGrid>())
    numbers = as<FloatGrid, BoolGrid>(*grid);
  else if (grid->isType<MaskGrid>())
    numbers = as<FloatGrid, MaskGrid>(*grid);
  // How far it is to the surface becomes how deep inside it is.
  if (numbers && numbers->getGridClass() == GRID_LEVEL_SET)
    tools::sdfToFogVolume(*numbers);
  return numbers;
}

openvdb::Vec3SGrid::Ptr colorsOf(const openvdb::GridBase::Ptr &grid) {
  using namespace openvdb;
  if (grid->isType<Vec3SGrid>())
    return gridPtrCast<Vec3SGrid>(grid);
  if (!grid->isType<Vec3DGrid>())
    return nullptr;
  // No tree of these is made of the other by itself.
  auto made = Vec3SGrid::create();
  auto accessor = made->getAccessor();
  for (auto it = gridPtrCast<Vec3DGrid>(grid)->cbeginValueOn(); it; ++it) {
    const Vec3f value(it.getValue());
    if (it.isVoxelValue())
      accessor.setValue(it.getCoord(), value);
    else
      accessor.addTile(it.getLevel(), it.getCoord(), value, true);
  }
  made->setTransform(grid->transform().copy());
  return made;
}

// What goes wrong in a file is thrown.
template <typename Work> bool attempt(const Work &work, std::string &error) {
  // More than once does no harm, and the codec may be used without the plugin.
  openvdb::initialize();
  try {
    return work();
  } catch (const std::exception &failed) {
    error = failed.what();
  } catch (...) {
    error = "It could not be read.";
  }
  return false;
}

} // namespace

const std::vector<std::string> &PhOpenVdbCodec::extensions() const {
  static const std::vector<std::string> kExtensions = {"vdb"};
  return kExtensions;
}

bool PhOpenVdbCodec::describe(const std::string &path, PhVolumeContents &out,
                              std::string &error) const {
  return attempt(
      [&] {
        out = {};
        openvdb::io::File file(path);
        file.open();
        if (const auto notes = file.getMetadata())
          out.writtenBy = writerOf(*notes);
        const auto grids = file.readAllGridMetadata();
        for (const auto &grid : *grids) {
          const auto kind = grid ? kindOf(*grid) : std::nullopt;
          if (!kind)
            continue;
          PhVolumeContents::Channel channel;
          channel.name = grid->getName();
          channel.kind = *kind;
          // Several of a name: the first is the one that is read by it.
          if (std::ranges::find(out.channels, channel.name,
                                &PhVolumeContents::Channel::name) !=
              out.channels.end())
            continue;
          if (out.writtenBy.empty())
            out.writtenBy = writerOf(*grid);
          const openvdb::Vec3d voxel = grid->voxelSize();
          channel.cellSize = float(std::min({voxel.x(), voxel.y(), voxel.z()}));
          const auto written = writtenBox(*grid);
          channel.box = boxOf(
              written
                  ? *written
                  : file.readGrid(channel.name)->evalActiveVoxelBoundingBox(),
              grid->transform());
          out.channels.push_back(std::move(channel));
        }
        return true;
      },
      error);
}

bool PhOpenVdbCodec::read(const std::string &path,
                          const PhVolumeRequest &request, PhVolumeCells &out,
                          std::string &error) const {
  return attempt(
      [&] {
        out = {};
        openvdb::io::File file(path);
        file.open();
        const auto numbers = [&](const std::string &name,
                                 PhVolumeCells::Channel<float> &into) {
          if (name.empty() || !file.hasGrid(name))
            return;
          if (const auto grid = numbersOf(file.readGrid(name)))
            into = cellsOf<NumberSum>(*grid, request);
        };
        numbers(request.density, out.density);
        numbers(request.heat, out.heat);
        if (!request.color.empty() && file.hasGrid(request.color))
          if (const auto grid = colorsOf(file.readGrid(request.color)))
            out.color = cellsOf<ColorSum>(*grid, request);
        return true;
      },
      error);
}

PH_REGISTRATION {
  PhType<PhOpenVdbCodec>("OpenVdbCodec")
      .module("OpenVDB")
      .constructor<>()
      .base<PhVolumeCodecInterface>()
      .typeMeta(PhMeta::Description, "Smoke and clouds from OpenVDB files");
}
