#include "PhAlembicArchive.hpp"

#include "codec/3d/Ph3dClip.hpp"
#include "core/PhLog.hpp"
#include "os/PhFilePath.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <unordered_map>
#include <utility>

#include <Alembic/AbcCoreFactory/IFactory.h>
#include <Alembic/AbcGeom/All.h>

using namespace Alembic::AbcGeom;

namespace {

// As many as read its moments ahead (PhMeshReel).
constexpr size_t kStreams = 4;

// What a unit is of the program that wrote the file, which the file does not
// say itself: metres, but for Maya, whose own are centimetres.
double unitOf(IArchive &archive) {
  const std::string writer =
      archive.getPtr()->getMetaData().get(kApplicationNameKey);
  return writer.find("Maya") != std::string::npos ||
                 writer.find("maya") != std::string::npos
             ? 0.01
             : 1.0;
}

bool isShape(const ObjectHeader &header) {
  return IPolyMesh::matches(header) || ISubD::matches(header) ||
         ICurves::matches(header);
}

// What nothing is made of, and what to call it.
const char *unreadKind(const ObjectHeader &header) {
  if (IPoints::matches(header))
    return "points";
  if (INuPatch::matches(header))
    return "NURBS surfaces";
  if (ILight::matches(header))
    return "lights";
  return nullptr;
}

std::vector<double> timesOf(const TimeSamplingPtr &sampling, size_t count) {
  std::vector<double> times;
  for (size_t i = 0; i < count; ++i) {
    const double time = sampling->getSampleTime(static_cast<index_t>(i));
    if (times.empty() || time > times.back())
      times.push_back(time);
  }
  return times;
}

// From top to bottom, degrees. Its aperture is in centimetres and its focal
// length in millimetres.
float fieldOfView(const CameraSample &sample) {
  return static_cast<float>(
      2.0 *
      std::atan2(sample.getVerticalAperture() * 5.0, sample.getFocalLength()) *
      180.0 / std::numbers::pi);
}

std::optional<Ph3dDecodeCamera> cameraOf(const CameraSample &sample,
                                         double unit) {
  const double width = sample.getHorizontalAperture();
  const double height = sample.getVerticalAperture();
  if (!(width > 0.0) || !(height > 0.0) || !(sample.getFocalLength() > 0.0))
    return std::nullopt;
  Ph3dDecodeCamera camera;
  camera.fieldOfView = fieldOfView(sample);
  camera.aspectRatio =
      static_cast<float>(width * sample.getLensSqueezeRatio() / height);
  camera.lensShift = PhVector2f(
      static_cast<float>(2.0 * sample.getHorizontalFilmOffset() / width),
      static_cast<float>(2.0 * sample.getVerticalFilmOffset() / height));
  camera.nearPlane = std::max(
      static_cast<float>(sample.getNearClippingPlane() * unit), 0.001f);
  camera.farPlane =
      std::max(static_cast<float>(sample.getFarClippingPlane() * unit),
               camera.nearPlane * 2.0f);
  return camera;
}

} // namespace

PhAlembicArchive::PhAlembicArchive(const std::string &filepath,
                                   const PhAlembicReadOptions &options)
    : _filepath(filepath) {
  Alembic::AbcCoreFactory::IFactory factory;
  factory.setOgawaNumStreams(kStreams);
  // ⚠️ Not mapped: a file that is written again while it is open would take the
  // app with it.
  factory.setOgawaReadStrategy(Alembic::AbcCoreFactory::IFactory::kFileStreams);
  factory.setPolicy(ErrorHandler::kQuietNoopPolicy);
  if (!PhAlembicStreams::areNeeded()) {
    _archive = factory.getArchive(filepath);
  } else if (_streams.open(filepath, kStreams)) {
    Alembic::AbcCoreFactory::IFactory::CoreType type;
    _archive = factory.getArchive(_streams.streams(), type);
  }
  if (!_archive.valid())
    throw std::runtime_error("it is no Alembic file, or an old one (HDF5)");
  _archive.getErrorHandler().setPolicy(ErrorHandler::kThrowPolicy);
  _frame.isZUp = options.isZUp;
  _frame.scale =
      options.metersPerUnit > 0.0 ? options.metersPerUnit : unitOf(_archive);
  const IObject top = _archive.getTop();
  for (size_t i = 0; i < top.getNumChildren(); ++i)
    open(top.getChild(i), -1);
  for (const auto &[kind, count] : _leftOut)
    PH_LOG_WARN("PhAlembicArchive: '{}' has {} ({}), which are not read",
                filepath, kind, count);
}

void PhAlembicArchive::open(const IObject &object, int parent) {
  const ObjectHeader &header = object.getHeader();
  if (const char *kind = unreadKind(header)) {
    ++_leftOut[kind];
    return;
  }
  // Hidden all along, with what is under it. One that comes and goes is there.
  IObject seen = object;
  const IVisibilityProperty visibility = GetVisibilityProperty(seen);
  if (visibility.valid() && visibility.getNumSamples() > 0) {
    if (visibility.isConstant() && GetVisibility(seen) == kVisibilityHidden)
      return;
    if (!visibility.isConstant())
      ++_leftOut["objects that come and go"];
  }

  const int index = static_cast<int>(_nodes.size());
  _nodes.push_back({object.getName(), parent, {}, {}, -1});
  if (isShape(header) || ICamera::matches(header)) {
    put(object, index);
    return;
  }
  if (IXform::matches(header)) {
    _nodes.back().xform = IXform(object, kWrapExisting);
    if (!_nodes.back().xform.getSchema().getInheritsXforms())
      _nodes.back().parent = -1;
  }
  // A program that has a shape beside its transform writes both; they are one
  // node here.
  if (object.getNumChildren() == 1) {
    const IObject only = object.getChild(0);
    IObject looked = only;
    if ((isShape(only.getHeader()) || ICamera::matches(only.getHeader())) &&
        GetVisibility(looked) != kVisibilityHidden) {
      put(only, index);
      return;
    }
  }
  for (size_t i = 0; i < object.getNumChildren(); ++i)
    open(object.getChild(i), index);
}

void PhAlembicArchive::put(const IObject &object, int node) {
  const std::string &path = object.getPtr()->getFullName();
  if (ICamera::matches(object.getHeader())) {
    _nodes[node].camera = static_cast<int>(_cameras.size());
    _cameras.push_back(
        {keyOf(object.getFullName()), ICamera(object, kWrapExisting)});
    return;
  }
  auto [found, isNew] =
      _shapeOf.try_emplace(path, static_cast<int>(_shapes.size()));
  if (isNew) {
    Shape shape{PhAlembicShape::of(object, _frame), {}};
    const auto &parts = shape.shape->parts();
    for (size_t p = 0; p < parts.size(); ++p) {
      std::string key = keyOf(parts[p].empty() ? path : path + "/" + parts[p]);
      _partOf[key] = {found->second, p};
      shape.keys.push_back(std::move(key));
    }
    _shapes.push_back(std::move(shape));
  }
  _nodes[node].shapes.push_back(found->second);
}

// Its own among all, and without what a key may not have (Ph3dDecodeResult):
// Maya's names have a colon.
std::string PhAlembicArchive::keyOf(std::string path) {
  std::ranges::replace_if(
      path, [](char c) { return c == ':' || c == '#'; }, '_');
  std::string key = path;
  for (int i = 2; _partOf.contains(key); ++i)
    key = path + "~" + std::to_string(i);
  return key;
}

void PhAlembicArchive::decode(Ph3dDecodeResult &out) const {
  Ph3dClip clip;
  size_t sheared = 0;
  for (const Node &from : _nodes) {
    const int index = static_cast<int>(out.nodes.size());
    Ph3dDecodeNode &node = out.nodes.emplace_back();
    node.name = from.name;
    node.parent = from.parent;
    node.camera = from.camera;

    // A camera alone on its node is turned with it.
    const Eigen::Matrix4d looking =
        from.camera >= 0 ? _frame.looking() : Eigen::Matrix4d::Identity();
    const auto poseAt = [&](const ISampleSelector &at, Ph3dPose &pose) {
      const Eigen::Matrix4d local =
          from.xform.valid()
              ? _frame.transform(
                    from.xform.getSchema().getValue(at).getMatrix())
              : Eigen::Matrix4d(Eigen::Matrix4d::Identity());
      return ph3dPose(local * looking, pose);
    };
    Ph3dPose pose;
    bool isSquare = poseAt(ISampleSelector(index_t(0)), pose);
    node.position = pose.position;
    node.rotation = pose.rotation;
    node.scale = pose.scale;
    if (from.xform.valid() && !from.xform.getSchema().isConstant()) {
      const auto &schema = from.xform.getSchema();
      const std::vector<double> times =
          timesOf(schema.getTimeSampling(), schema.getNumSamples());
      std::vector<Ph3dPose> poses;
      for (const double time : times) {
        isSquare = poseAt(ISampleSelector(time), pose) && isSquare;
        poses.push_back(pose);
      }
      clip.addPoses(index, times, poses);
    }
    sheared += !isSquare;

    if (from.camera < 0)
      continue;
    const auto &schema = _cameras[from.camera].camera.getSchema();
    if (schema.getNumSamples() > 1 && !schema.isConstant()) {
      const std::vector<double> times =
          timesOf(schema.getTimeSampling(), schema.getNumSamples());
      std::vector<float> angles;
      for (const double time : times)
        angles.push_back(fieldOfView(schema.getValue(ISampleSelector(time))));
      clip.add(index, Ph3dDecodeChannel::Property::FieldOfView, times,
               std::move(angles));
    }
  }
  if (sheared > 0)
    PH_LOG_WARN("PhAlembicArchive: {} transforms of '{}' are sheared, which is "
                "left out",
                sheared, _filepath);

  for (const Camera &from : _cameras) {
    const auto &schema = from.camera.getSchema();
    Ph3dDecodeCamera camera;
    if (schema.getNumSamples() > 0)
      if (auto read = cameraOf(schema.getValue(), _frame.scale))
        camera = std::move(*read);
    camera.name = from.camera.getName();
    camera.key = from.key;
    out.cameras.push_back(std::move(camera));
  }

  // All begins with the first that moves.
  double start = clip.start();
  for (const Shape &shape : _shapes)
    if (!shape.shape->times().empty())
      start = std::min(start, shape.shape->times().front());
  clip.finish(PhFilePath::toUtf8(PhFilePath::fromUtf8(_filepath).stem()), start,
              1.0, out);
  // The meshes are mirrored as they are read.
  ph3dMirrorDepth(out);

  // Sets of one name are one material.
  std::unordered_map<std::string, int> materials;
  std::vector<std::vector<int>> primitives(_shapes.size());
  for (size_t s = 0; s < _shapes.size(); ++s) {
    const Shape &from = _shapes[s];
    const auto &parts = from.shape->parts();
    for (size_t p = 0; p < parts.size(); ++p) {
      Ph3dDecodePrimitive primitive;
      primitive.mesh = from.shape->mesh(p);
      primitive.key = from.keys[p];
      for (const double time : from.shape->times())
        primitive.moves.push_back(time - start);
      if (primitive.mesh.topology == Ph3dDecodeTopology::Triangles) {
        const bool isSet = !parts[p].empty();
        const std::string key =
            isSet ? "set/" + parts[p] : "own" + from.keys[p];
        const auto [found, isNew] =
            materials.try_emplace(key, static_cast<int>(out.materials.size()));
        if (isNew) {
          Ph3dDecodeMaterial material;
          material.name = isSet ? parts[p] : from.shape->name();
          material.key = key;
          std::ranges::replace_if(
              material.key, [](char c) { return c == ':' || c == '#'; }, '_');
          // What writes these files shows both sides, and a cloth has no more.
          material.doubleSided = true;
          out.materials.push_back(std::move(material));
        }
        primitive.material = found->second;
      }
      primitives[s].push_back(static_cast<int>(out.primitives.size()));
      out.primitives.push_back(std::move(primitive));
    }
    if (from.shape->times().empty())
      from.shape->forget();
  }
  for (size_t n = 0; n < _nodes.size(); ++n)
    for (const int shape : _nodes[n].shapes)
      out.nodes[n].primitives.insert(out.nodes[n].primitives.end(),
                                     primitives[shape].begin(),
                                     primitives[shape].end());
}

bool PhAlembicArchive::moment(const std::string &key, size_t index,
                              Ph3dDecodeMoment &out) const {
  const auto found = _partOf.find(key);
  if (found == _partOf.end())
    return false;
  _shapes[found->second.shape].shape->moment(found->second.part, index, out);
  return true;
}
