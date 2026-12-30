#include "graph/nodes/points/PhPointsSourceNodes.hpp"

#include "core/PhMesh3d.hpp"
#include "core/PhPointCloud.hpp"
#include "device/depthcamera/PhDepthCamera.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhMeshSurfaceTable.hpp"
#include "render/PhPointOps.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/control/PhTableResource.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

struct PhPointsFromMeshNode::Impl {
  explicit Impl(PhPointsFromMeshNode *node) : status(node) {}

  PhRef<PhMesh3dResource> mesh;
  PhPointsOnMesh placing = PhPointsOnMesh::Surface;
  int count = 10000;
  int seed = 0;
  PhStatus status;

  PhMeshSurfaceTable table;
  // What the points on the output were made of. The mesh is held, so that its
  // address cannot come back as another's.
  using Made = std::tuple<std::shared_ptr<PhMesh3dResource>, uint64_t,
                          PhPointsOnMesh, int, int>;
  std::optional<Made> made;
};

PhPointsFromMeshNode::PhPointsFromMeshNode()
    : _impl(std::make_unique<Impl>(this)) {
  setName("Points From Mesh");
  // A mesh changes without the node being told.
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("points", "points");
}

PhPointsFromMeshNode::~PhPointsFromMeshNode() = default;

PhRef<PhMesh3dResource> PhPointsFromMeshNode::mesh() const {
  return _impl->mesh;
}
void PhPointsFromMeshNode::setMesh(PhRef<PhMesh3dResource> mesh) {
  if (_impl->mesh.shared() == mesh.shared())
    return;
  _impl->mesh = std::move(mesh);
  notifyPropertyChanged("mesh");
}

PhPointsOnMesh PhPointsFromMeshNode::placing() const { return _impl->placing; }
void PhPointsFromMeshNode::setPlacing(PhPointsOnMesh placing) {
  if (_impl->placing == placing)
    return;
  _impl->placing = placing;
  notifyPropertyChanged("placing");
}

int PhPointsFromMeshNode::count() const { return _impl->count; }
void PhPointsFromMeshNode::setCount(int count) {
  count = std::clamp(count, 1, int(PhGpuPoints::MostPoints));
  if (_impl->count == count)
    return;
  _impl->count = count;
  notifyPropertyChanged("count");
}

int PhPointsFromMeshNode::seed() const { return _impl->seed; }
void PhPointsFromMeshNode::setSeed(int seed) {
  if (_impl->seed == seed)
    return;
  _impl->seed = seed;
  notifyPropertyChanged("seed");
}

PhDiagnostic PhPointsFromMeshNode::status() const {
  return _impl->status.get();
}

void PhPointsFromMeshNode::process() {
  Impl &d = *_impl;
  const auto shape = d.mesh.shared();
  PhGraphPort &out = *findOutput("points");
  const auto none = [&] {
    d.made.reset();
    out.setValue(PhVariant());
  };
  if (!shape) {
    d.status.info("Choose the mesh to make points on.");
    return none();
  }
  const Impl::Made wanted{shape, shape->version(), d.placing, d.count, d.seed};
  if (d.made == wanted)
    return;
  const auto view = shape->view();
  if (!view || !view.vertexBuffer()) {
    d.status.info("Waiting for the mesh.");
    return none();
  }
  PhPointOps::MeshSource source;
  source.vertices = view.vertexBuffer();
  source.vertexLayout = view.vertexLayout();
  source.seed = static_cast<uint32_t>(d.seed);
  source.bounds = shape->localBounds();
  if (d.placing == PhPointsOnMesh::Surface) {
    if (!d.table.update(shape->mesh())) {
      d.status.warning("The mesh has no surface.");
      return none();
    }
    source.triangles = d.table.buffer();
    source.available = d.table.triangleCount();
    source.count = static_cast<uint32_t>(d.count);
  } else {
    source.available = source.count = view.mesh().vertexCount();
  }
  auto points = PhPointOps::fromMesh(source);
  if (!points) {
    d.status.error("The GPU could not make the points.");
    return none();
  }
  d.status.ok(std::format("{} points.", points->count()));
  d.made = wanted;
  out.setValue(PhVariant(std::move(points)));
}

struct PhPointsFromDepthNode::Impl {
  explicit Impl(PhPointsFromDepthNode *node) : status(node) {}

  PhDepthOps::PointCloudParams params{.stride = 1};
  PhDepthToPoints points;
  PhStatus status;
};

PhPointsFromDepthNode::PhPointsFromDepthNode()
    : _impl(std::make_unique<Impl>(this)) {
  setName("Points From Depth");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("frame", "depthFrame");
  addOutput("points", "points");
}

PhPointsFromDepthNode::~PhPointsFromDepthNode() = default;

int PhPointsFromDepthNode::stride() const { return _impl->params.stride; }
void PhPointsFromDepthNode::setStride(int stride) {
  stride = std::max(1, stride);
  if (_impl->params.stride == stride)
    return;
  _impl->params.stride = stride;
  notifyPropertyChanged("stride");
}

float PhPointsFromDepthNode::minDepth() const { return _impl->params.minDepth; }
void PhPointsFromDepthNode::setMinDepth(float metres) {
  metres = std::max(0.0f, metres);
  if (_impl->params.minDepth == metres)
    return;
  _impl->params.minDepth = metres;
  notifyPropertyChanged("minDepth");
}

float PhPointsFromDepthNode::maxDepth() const { return _impl->params.maxDepth; }
void PhPointsFromDepthNode::setMaxDepth(float metres) {
  metres = std::max(0.0f, metres);
  if (_impl->params.maxDepth == metres)
    return;
  _impl->params.maxDepth = metres;
  notifyPropertyChanged("maxDepth");
}

PhSensorAxes PhPointsFromDepthNode::axes() const { return _impl->params.axes; }
void PhPointsFromDepthNode::setAxes(PhSensorAxes axes) {
  if (_impl->params.axes == axes)
    return;
  _impl->params.axes = axes;
  notifyPropertyChanged("axes");
}

PhDiagnostic PhPointsFromDepthNode::status() const {
  return _impl->status.get();
}

void PhPointsFromDepthNode::process() {
  Impl &d = *_impl;
  const auto frame = findInput("frame")->value().getAs<PhDepthFrame>();
  std::shared_ptr<PhGpuPoints> points;
  if (!frame) {
    d.status.info("Waiting for a depth image.");
  } else {
    points = d.points.make(*frame, d.params);
    if (points)
      d.status.ok("Ready");
    else
      d.status.error("The GPU could not make points of the depth image.");
  }
  findOutput("points")->setValue(points ? PhVariant(std::move(points))
                                        : PhVariant());
}

// --- Points From Table -------------------------------------------------------

struct PhPointsFromTableNode::Impl {
  explicit Impl(PhPointsFromTableNode *node) : status(node) {}

  PhRef<PhTableResource> table;
  PhStatus status;
  uint64_t seen = 0;
  bool read = false;
};

PhPointsFromTableNode::PhPointsFromTableNode()
    : _impl(std::make_unique<Impl>(this)) {
  setName("Points From Table");
  // A table is written from anywhere, and nothing here says so.
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("pointCloud", "pointCloud");
  addOutput("count", "number");
}

PhPointsFromTableNode::~PhPointsFromTableNode() = default;

PhRef<PhTableResource> PhPointsFromTableNode::table() const {
  return _impl->table.shared();
}
void PhPointsFromTableNode::setTable(PhRef<PhTableResource> table) {
  if (_impl->table.shared() == table.shared())
    return;
  _impl->table = table.shared();
  _impl->read = false;
  notifyPropertyChanged("table");
}

PhDiagnostic PhPointsFromTableNode::status() const {
  return _impl->status.get();
}

void PhPointsFromTableNode::onStart() {
  PhGraphNode::onStart();
  _impl->read = false;
}

void PhPointsFromTableNode::process() {
  const auto table = _impl->table.shared();
  if (!table) {
    _impl->status.error("No table: choose a Table asset");
    return;
  }
  const uint64_t changes = table->changes();
  if (std::exchange(_impl->read, true) && changes == _impl->seen)
    return;
  _impl->seen = changes;

  static const std::array<std::string, 8> kColumns = {
      "x", "y", "z", "r", "g", "b", "a", "intensity"};
  const auto columns = table->numbersOf(kColumns);
  size_t count = 0;
  for (size_t c = 0; c < 3; ++c)
    count = std::max(count, columns[c].size());
  // Of a column there is none of, what a point has by itself.
  const auto number = [&](size_t column, size_t row, float otherwise) {
    return row < columns[column].size()
               ? static_cast<float>(columns[column][row])
               : otherwise;
  };
  std::vector<PhPointCloud::Point> points(count);
  for (size_t i = 0; i < count; ++i) {
    points[i].position = {number(0, i, 0.0f), number(1, i, 0.0f),
                          number(2, i, 0.0f)};
    points[i].color = PhColor(number(3, i, 1.0f), number(4, i, 1.0f),
                              number(5, i, 1.0f), number(6, i, 1.0f));
    points[i].intensity = number(7, i, 0.0f);
  }
  auto cloud = std::make_shared<PhPointCloud>();
  cloud->setPoints(points);
  if (columns[0].empty() && columns[1].empty() && columns[2].empty() &&
      table->rowCount() > 0)
    _impl->status.error("The table has no column x, y or z");
  else
    _impl->status.ok(std::format("{} points", count));
  findOutput("count")->setValue(PhVariant(static_cast<double>(count)));
  findOutput("pointCloud")->setValue(PhVariant(std::move(cloud)));
}

PH_REGISTRATION {
  PhEnum<PhPointsOnMesh>("PointsOnMesh")
      .module("Graph")
      .value("Surface", PhPointsOnMesh::Surface)
      .value("Vertices", PhPointsOnMesh::Vertices);

  PhType<PhPointsFromMeshNode>("PointsFromMeshNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Points")
      .typeMeta(PhMeta::Label, "Points From Mesh")
      .typeMeta(PhMeta::Description,
                "Points on a mesh, made on the GPU: over its surface or on its "
                "vertices.")
      .property("mesh", &PhPointsFromMeshNode::mesh,
                &PhPointsFromMeshNode::setMesh)
      .property("placing", &PhPointsFromMeshNode::placing,
                &PhPointsFromMeshNode::setPlacing)
      .meta(PhMeta::Description,
            "Spread evenly over the surface, or one on each vertex.")
      .property("count", &PhPointsFromMeshNode::count,
                &PhPointsFromMeshNode::setCount)
      .meta(PhMeta::EditorVisibleWhen, "placing")
      .meta(PhMeta::EditorVisibleEquals, PhPointsOnMesh::Surface)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, int(PhGpuPoints::MostPoints))
      .property("seed", &PhPointsFromMeshNode::seed,
                &PhPointsFromMeshNode::setSeed)
      .meta(PhMeta::EditorVisibleWhen, "placing")
      .meta(PhMeta::EditorVisibleEquals, PhPointsOnMesh::Surface)
      .meta(PhMeta::Description, "Another one spreads them another way.")
      .readOnlyProperty("status", &PhPointsFromMeshNode::status);

  PhType<PhPointsFromDepthNode>("PointsFromDepthNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Points")
      .typeMeta(PhMeta::Label, "Points From Depth")
      .typeMeta(PhMeta::Description,
                "A depth camera's image as points, made on the GPU.")
      .property("stride", &PhPointsFromDepthNode::stride,
                &PhPointsFromDepthNode::setStride)
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Description,
            "Every how manyth pixel of a row, and every how manyth row.")
      .property("minDepth", &PhPointsFromDepthNode::minDepth,
                &PhPointsFromDepthNode::setMinDepth)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "Nearer readings are left out. 0 is the camera's own range.")
      .property("maxDepth", &PhPointsFromDepthNode::maxDepth,
                &PhPointsFromDepthNode::setMaxDepth)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Description,
            "Farther readings are left out. 0 is the camera's own range.")
      .property("axes", &PhPointsFromDepthNode::axes,
                &PhPointsFromDepthNode::setAxes)
      .readOnlyProperty("status", &PhPointsFromDepthNode::status);

  PhType<PhPointsFromTableNode>("PointsFromTableNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Points")
      .typeMeta(PhMeta::Label, "Points From Table")
      .typeMeta(PhMeta::Description,
                "The rows of a Table as points: columns x, y and z in metres, "
                "and if it has them r, g, b and a from 0 to 1, and intensity.")
      .property("table", &PhPointsFromTableNode::table,
                &PhPointsFromTableNode::setTable)
      .readOnlyProperty("status", &PhPointsFromTableNode::status)
      .meta(PhMeta::Description, "Whether it has points to read.");
}
