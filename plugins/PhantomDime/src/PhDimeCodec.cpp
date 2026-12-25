#include "PhDimeCodec.hpp"

#include "core/PhLog.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <limits>
#include <memory>
#include <string_view>
#include <unordered_map>

#include <dime/Input.h>
#include <dime/Layer.h>
#include <dime/Model.h>
#include <dime/State.h>
#include <dime/convert/convert.h>
#include <dime/convert/layerdata.h>
#include <dime/entities/Entity.h>
#include <dime/entities/Insert.h>
#include <dime/sections/HeaderSection.h>

// dime's per-entity tessellation. Compiled into the library with external
// linkage, but its header (src/convert/convert_funcs.h) is not installed.
void convert_3dface(const dimeEntity *, const dimeState *, dxfLayerData *,
                    dxfConverter *);
void convert_line(const dimeEntity *, const dimeState *, dxfLayerData *,
                  dxfConverter *);
void convert_circle(const dimeEntity *, const dimeState *, dxfLayerData *,
                    dxfConverter *);
void convert_ellipse(const dimeEntity *, const dimeState *, dxfLayerData *,
                     dxfConverter *);
void convert_arc(const dimeEntity *, const dimeState *, dxfLayerData *,
                 dxfConverter *);
void convert_solid(const dimeEntity *, const dimeState *, dxfLayerData *,
                   dxfConverter *);
void convert_trace(const dimeEntity *, const dimeState *, dxfLayerData *,
                   dxfConverter *);
void convert_polyline(const dimeEntity *, const dimeState *, dxfLayerData *,
                      dxfConverter *);
void convert_lwpolyline(const dimeEntity *, const dimeState *, dxfLayerData *,
                        dxfConverter *);

namespace {

constexpr int ByBlock = 0;
constexpr int ByLayer = 256;
constexpr int White = 7;

// Metres per unit for $INSUNITS 0..20. Unitless (0) is left to the caller.
constexpr std::array<double, 21> InsUnitsToMetres = {0.0,
                                                     0.0254,
                                                     0.3048,
                                                     1609.344,
                                                     0.001,
                                                     0.01,
                                                     1.0,
                                                     1000.0,
                                                     2.54e-8,
                                                     2.54e-5,
                                                     0.9144,
                                                     1e-10,
                                                     1e-9,
                                                     1e-6,
                                                     0.1,
                                                     10.0,
                                                     100.0,
                                                     1e9,
                                                     1.495978707e11,
                                                     9.4607304725808e15,
                                                     3.0856775814913673e16};

// A drawing with no declared unit is almost always millimetres.
constexpr double DefaultUnitScale = 0.001;
constexpr double DefaultMaxErrorMetres = 0.0001;

double headerUnitScale(const dimeModel &model) {
  const auto *section = model.findSection("HEADER");
  if (!section)
    return 0.0;
  const auto *header = static_cast<const dimeHeaderSection *>(section);
  int groupCode = 0;
  dimeParam param;
  if (header->getVariable("$INSUNITS", &groupCode, &param, 1) != 1)
    return 0.0;
  const int units = param.int16_data;
  return units > 0 && units < static_cast<int>(InsUnitsToMetres.size())
             ? InsUnitsToMetres[units]
             : 0.0;
}

// In a block, layer "0" means "whatever layer the reference is on".
const dimeLayer *effectiveLayer(const dimeEntity *entity,
                                const dimeState *state) {
  const dimeLayer *layer = entity->getLayer();
  const dimeInsert *insert = state->getCurrentInsert();
  if (insert && (!layer || std::string_view(layer->getLayerName()) == "0"))
    return insert->getLayer();
  return layer;
}

int layerColor(const dimeLayer *layer) {
  // A negative colour is a layer switched off; it still has one.
  return layer ? std::abs(layer->getColorNumber()) : White;
}

int resolveColor(const dimeEntity *entity, const dimeState *state) {
  int color = entity->getColorNumber();
  if (color == ByLayer) {
    color = layerColor(effectiveLayer(entity, state));
  } else if (color == ByBlock) {
    // Only the innermost reference is known, so a BYBLOCK reference inside
    // another one lands on white, which is also what an unreferenced BYBLOCK
    // draws as.
    const dimeInsert *insert = state->getCurrentInsert();
    color = insert ? insert->getColorNumber() : White;
    if (color == ByLayer)
      color = layerColor(insert->getLayer());
  }
  color = std::abs(color);
  return color >= 1 && color <= 255 ? color : White;
}

struct LayerGeometry {
  std::string name;
  // dime's converter keeps one bucket per colour; one converter per layer is
  // what keeps the layers apart.
  std::unique_ptr<dxfConverter> converter;
};

struct Traversal {
  std::vector<LayerGeometry> layers;
  std::unordered_map<std::string, size_t> layerIndex;
  float maxError = 0.0f;

  dxfConverter &converterFor(const std::string &layer) {
    auto [it, inserted] = layerIndex.emplace(layer, layers.size());
    if (inserted) {
      auto converter = std::make_unique<dxfConverter>();
      converter->setMaxerr(maxError);
      // A drawing: widths, solids and faces are outlined, never filled.
      converter->setFillmode(false);
      layers.push_back({layer, std::move(converter)});
    }
    return *layers[it->second].converter;
  }
};

bool visitEntity(const dimeState *const state, dimeEntity *entity,
                 void *userdata) {
  auto &traversal = *static_cast<Traversal *>(userdata);
  const dimeLayer *layer = effectiveLayer(entity, state);
  dxfConverter &converter =
      traversal.converterFor(layer ? layer->getLayerName() : "0");
  dxfLayerData *data = converter.getLayerData(resolveColor(entity, state));
  data->setFillmode(false);

  switch (entity->typeId()) {
  case dimeBase::dime3DFaceType:
    convert_3dface(entity, state, data, &converter);
    break;
  case dimeBase::dimeSolidType:
    convert_solid(entity, state, data, &converter);
    break;
  case dimeBase::dimeTraceType:
    convert_trace(entity, state, data, &converter);
    break;
  case dimeBase::dimeArcType:
    convert_arc(entity, state, data, &converter);
    break;
  case dimeBase::dimeCircleType:
    convert_circle(entity, state, data, &converter);
    break;
  case dimeBase::dimeEllipseType:
    convert_ellipse(entity, state, data, &converter);
    break;
  case dimeBase::dimeLineType:
    convert_line(entity, state, data, &converter);
    break;
  case dimeBase::dimeLWPolylineType:
    convert_lwpolyline(entity, state, data, &converter);
    break;
  case dimeBase::dimePolylineType:
    convert_polyline(entity, state, data, &converter);
    break;
  default:
    // POINT, TEXT, SPLINE, ...: nothing a line mesh can show yet.
    break;
  }
  return true;
}

struct RawPoint {
  dimeVec3f position;
  int color = White;
};

// dime's line strips, flattened into segments: indices separated by -1 into
// the bucket's de-duplicated points.
void collectSegments(dxfLayerData &data, std::vector<RawPoint> &points,
                     std::vector<uint32_t> &indices) {
  const auto base = static_cast<uint32_t>(points.size());
  const int pointCount = data.linebsp.numPoints();
  for (int i = 0; i < pointCount; ++i) {
    RawPoint point;
    data.linebsp.getPoint(i, point.position);
    point.color = data.colidx;
    points.push_back(point);
  }
  const int count = data.lineindices.count();
  for (int i = 0; i + 1 < count; ++i) {
    const int a = data.lineindices[i];
    const int b = data.lineindices[i + 1];
    if (a < 0 || b < 0 || a >= pointCount || b >= pointCount)
      continue;
    indices.push_back(base + static_cast<uint32_t>(a));
    indices.push_back(base + static_cast<uint32_t>(b));
  }
}

PhColor aciToColor(int color) {
  dxfdouble r = 1.0f, g = 1.0f, b = 1.0f;
  dimeLayer::colorToRGB(color, r, g, b);
  // The palette is of colours as they are seen; a model's are light.
  const auto light = [](dxfdouble seen) {
    return std::pow(static_cast<float>(seen), 2.2f);
  };
  return PhColor(light(r), light(g), light(b), 1.0f);
}

} // namespace

const char *PhDimeCodec::name() const { return "dime"; }

const std::vector<std::string> &PhDimeCodec::extensions() const {
  static const std::vector<std::string> extensions{"dxf"};
  return extensions;
}

bool PhDimeCodec::decode(const std::string &filepath, Ph3dDecodeResult &out,
                         const Ph3dDecodeParams &params) const {
#ifdef _WIN32
  std::FILE *file = _wfopen(PhFilePath::fromUtf8(filepath).c_str(), L"rb");
#else
  std::FILE *file = std::fopen(filepath.c_str(), "rb");
#endif
  if (!file) {
    PH_LOG_WARN("PhDimeCodec: cannot open '{}'", filepath);
    return false;
  }
  const std::unique_ptr<std::FILE, int (*)(std::FILE *)> closer(file,
                                                                std::fclose);

  dimeInput input;
  dimeModel model;
  if (!input.setFileHandle(file) || !model.read(&input)) {
    PH_LOG_WARN("PhDimeCodec: '{}' is not a readable DXF (near byte {})",
                filepath, input.getFilePosition());
    return false;
  }

  auto param = [&params](std::string_view key) -> const PhVariant * {
    const auto it = params.find(std::string(key));
    return it != params.end() && it->second.isValid() ? &it->second : nullptr;
  };

  double unitScale = headerUnitScale(model);
  if (unitScale <= 0.0)
    unitScale = DefaultUnitScale;
  if (const auto *value = param("unitScale"); value && value->toDouble() > 0.0)
    unitScale = value->toDouble();
  double maxError = DefaultMaxErrorMetres;
  if (const auto *value = param("maxError"); value && value->toDouble() > 0.0)
    maxError = value->toDouble();
  const bool recenter = param("recenter") ? param("recenter")->toBool() : true;

  Traversal traversal;
  traversal.maxError = static_cast<float>(maxError / unitScale);
  if (!model.traverseEntities(visitEntity, &traversal, false, true, false))
    return false;

  struct Layer {
    std::string name;
    std::vector<RawPoint> points;
    std::vector<uint32_t> indices;
  };
  std::vector<Layer> layers;
  dimeVec3f lo(std::numeric_limits<float>::max(),
               std::numeric_limits<float>::max(),
               std::numeric_limits<float>::max());
  dimeVec3f hi(-lo.x, -lo.y, -lo.z);
  for (auto &geometry : traversal.layers) {
    Layer layer{geometry.name, {}, {}};
    dxfLayerData **buckets = geometry.converter->getLayerData();
    for (int i = 0; i < 255; ++i)
      if (buckets[i])
        collectSegments(*buckets[i], layer.points, layer.indices);
    if (layer.indices.empty())
      continue;
    for (const auto &point : layer.points) {
      lo.x = std::min(lo.x, point.position.x);
      lo.y = std::min(lo.y, point.position.y);
      lo.z = std::min(lo.z, point.position.z);
      hi.x = std::max(hi.x, point.position.x);
      hi.y = std::max(hi.y, point.position.y);
      hi.z = std::max(hi.z, point.position.z);
    }
    layers.push_back(std::move(layer));
  }
  if (layers.empty()) {
    PH_LOG_WARN("PhDimeCodec: '{}' has no line geometry", filepath);
    return false;
  }

  const double cx = recenter ? (double(lo.x) + hi.x) * 0.5 : 0.0;
  const double cy = recenter ? (double(lo.y) + hi.y) * 0.5 : 0.0;
  const double cz = recenter ? (double(lo.z) + hi.z) * 0.5 : 0.0;

  for (auto &layer : layers) {
    Ph3dDecodePrimitive primitive;
    primitive.mesh.name = layer.name;
    primitive.mesh.topology = Ph3dDecodeTopology::Lines;
    primitive.mesh.vertices.reserve(layer.points.size());
    for (const auto &point : layer.points) {
      Ph3dDecodeVertex vertex;
      // DXF is Z-up; the engine is Y-up. The drawing plane lies on the ground,
      // read the right way round from the Top view after ph3dMirrorDepth.
      vertex.position =
          PhVector3f(static_cast<float>((point.position.x - cx) * unitScale),
                     static_cast<float>((point.position.z - cz) * unitScale),
                     static_cast<float>(-(point.position.y - cy) * unitScale));
      vertex.normal = PhVector3f::Zero();
      vertex.color = aciToColor(point.color);
      vertex.texCoord = PhVector2f::Zero();
      primitive.mesh.vertices.push_back(vertex);
    }
    primitive.mesh.indices = std::move(layer.indices);
    out.primitives.push_back(std::move(primitive));
  }
  ph3dMirrorDepth(out); // DXF is right handed
  return true;
}

PH_REGISTRATION {
  PhType<PhDimeCodec>("DimeCodec")
      .module("Dime")
      .constructor<>()
      .base<Ph3dCodecInterface>();
}
