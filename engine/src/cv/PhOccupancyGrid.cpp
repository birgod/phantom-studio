#include "cv/PhOccupancyGrid.hpp"

#include "core/PhImage.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>

std::shared_ptr<const PhImage>
phSensorPicture(const PhOccupancyGridFrame &frame, const PhSensorViewParams &) {
  if (frame.width <= 0 || frame.height <= 0)
    return nullptr;
  auto image = std::make_shared<PhImage>(frame.width, frame.height,
                                         PhPixelFormat::RGBA8);
  for (int j = 0; j < frame.height; ++j)
    for (int i = 0; i < frame.width; ++i) {
      uint8_t *p =
          image->data() +
          (static_cast<size_t>(frame.height - 1 - j) * frame.width + i) * 4;
      const int8_t cell = frame.at(i, j);
      const uint8_t shade = cell < 0 ? 0 : cell >= 50 ? 20 : 235;
      p[0] = p[1] = p[2] = shade;
      p[3] = cell < 0 ? 0 : 255;
    }
  return image;
}

std::shared_ptr<PhPointCloud> phSensorPoints(const PhOccupancyGridFrame &frame,
                                             const PhSensorViewParams &) {
  std::vector<PhPointCloud::Point> points;
  for (int j = 0; j < frame.height; ++j)
    for (int i = 0; i < frame.width; ++i) {
      const int8_t cell = frame.at(i, j);
      if (cell < 0)
        continue;
      const PhVector3f at(frame.originX + (i + 0.5f) * frame.cellSize,
                          frame.floorY,
                          frame.originZ + (j + 0.5f) * frame.cellSize);
      points.push_back({at,
                        cell >= 50 ? PhColor(0.9f, 0.15f, 0.1f)
                                   : PhColor(0.75f, 0.85f, 0.8f),
                        static_cast<float>(cell)});
    }
  auto cloud = std::make_shared<PhPointCloud>();
  cloud->setPoints(points);
  return cloud;
}

std::optional<float> phFindFloorHeight(const PhVoxelGrid &grid,
                                       std::optional<float> cameraY) {
  // Voxels per layer, and the heights of their points.
  struct Layer {
    int count = 0;
    double heights = 0.0;
  };
  std::map<int, Layer> layers;
  for (const PhVoxelGrid::Voxel &voxel : grid.voxels()) {
    Layer &layer = layers[voxel.index.y()];
    ++layer.count;
    layer.heights += voxel.centroid.y();
  }
  if (cameraY) {
    const Layer *busiest = nullptr;
    for (const auto &[y, layer] : layers) {
      const double height = layer.heights / layer.count;
      if (height <= *cameraY - 0.1 && height >= *cameraY - 2.0 &&
          (!busiest || layer.count > busiest->count))
        busiest = &layer;
    }
    if (busiest && busiest->count >= 20)
      return static_cast<float>(busiest->heights / busiest->count);
  }
  int busiest = 0;
  for (const auto &[y, layer] : layers)
    busiest = std::max(busiest, layer.count);
  // A floor is wide: a third of the busiest layer, and more than a few
  // stray readings below it.
  for (const auto &[y, layer] : layers)
    if (layer.count >= std::max(20, busiest / 3))
      return static_cast<float>(layer.heights / layer.count);
  return std::nullopt;
}

PhOccupancyGridFrame phOccupancyGrid(const PhVoxelGrid &grid,
                                     const PhOccupancyOptions &options) {
  PhOccupancyGridFrame frame;
  const std::optional<float> floor =
      options.floorY ? options.floorY
                     : phFindFloorHeight(grid, options.cameraY);
  const std::vector<PhVoxelGrid::Voxel> voxels = grid.voxels();
  if (!floor || voxels.empty())
    return frame;

  int minX = std::numeric_limits<int>::max(),
      maxX = std::numeric_limits<int>::min();
  int minZ = minX, maxZ = maxX;
  for (const PhVoxelGrid::Voxel &voxel : voxels) {
    minX = std::min(minX, voxel.index.x());
    maxX = std::max(maxX, voxel.index.x());
    minZ = std::min(minZ, voxel.index.z());
    maxZ = std::max(maxZ, voxel.index.z());
  }
  frame.cellSize = grid.voxelSize();
  frame.width = maxX - minX + 1;
  frame.height = maxZ - minZ + 1;
  frame.originX = minX * frame.cellSize;
  frame.originZ = minZ * frame.cellSize;
  frame.floorY = *floor;
  frame.cells.assign(static_cast<size_t>(frame.width) * frame.height, -1);
  const auto cellOf = [&](const PhVoxelGrid::Voxel &voxel) {
    return static_cast<size_t>(voxel.index.z() - minZ) * frame.width +
           (voxel.index.x() - minX);
  };

  // Each column's floor: its lowest voxel near the map's floor.
  constexpr float kNone = std::numeric_limits<float>::infinity();
  std::vector<float> floorAt(frame.cells.size(), kNone);
  for (const PhVoxelGrid::Voxel &voxel : voxels) {
    float &low = floorAt[cellOf(voxel)];
    if (std::abs(voxel.centroid.y() - *floor) <= options.floorSearch)
      low = std::min(low, voxel.centroid.y());
  }
  // A column with none takes its nearest's, breadth first, so far.
  const int reach = static_cast<int>(options.floorReach / frame.cellSize);
  std::vector<int> steps(frame.cells.size(), -1);
  std::vector<size_t> front;
  for (size_t c = 0; c < floorAt.size(); ++c)
    if (floorAt[c] != kNone) {
      steps[c] = 0;
      front.push_back(c);
    }
  for (size_t at = 0; at < front.size(); ++at) {
    const size_t c = front[at];
    if (steps[c] >= reach)
      continue;
    const int i = static_cast<int>(c % frame.width);
    const int j = static_cast<int>(c / frame.width);
    for (const auto [di, dj] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) {
      const int ni = i + di, nj = j + dj;
      if (ni < 0 || nj < 0 || ni >= frame.width || nj >= frame.height)
        continue;
      const size_t n = static_cast<size_t>(nj) * frame.width + ni;
      if (steps[n] >= 0)
        continue;
      steps[n] = steps[c] + 1;
      floorAt[n] = floorAt[c];
      front.push_back(n);
    }
  }

  for (const PhVoxelGrid::Voxel &voxel : voxels) {
    const size_t c = cellOf(voxel);
    const float ground = floorAt[c] != kNone ? floorAt[c] : *floor;
    const float over = voxel.centroid.y() - ground;
    int8_t &cell = frame.cells[c];
    if (over >= options.obstacleLow && over <= options.obstacleHigh)
      cell = 100;
    else if (std::abs(over) <= options.floorTolerance && cell < 0)
      cell = 0;
  }
  return frame;
}
