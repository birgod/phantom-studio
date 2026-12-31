#include "resource/3d/PhGraphMaterial3dResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhByteArray.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhCutoutShader.hpp"
#include "render/PhSceneColor.hpp"
#include "render/PhSceneDepth.hpp"
#include "render/PhShaderGraphInputs.hpp"
#include "render/PhVertexOffset.hpp"
#include "resource/color/PhColorLutResource.hpp"
#include "resource/graph/PhShaderGraphResource.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace {

using Program = PhShaderGraphProgram;

// The start of the shader's block (PhShaderGraphProgram); the values follow.
struct GraphMaterialBlock {
  float camera[4];
  float params[4];
  int32_t textures[4];
};
static_assert(sizeof(GraphMaterialBlock) == 48,
              "GraphMaterialBlock must be 48 bytes");

// Matches surface.frag.hlsl under PH_SURFACE_UNLIT.
struct PlaceholderBlock {
  float baseColor[4];
  int32_t flags[4];
  float unlitParams[4];
};
static_assert(sizeof(PlaceholderBlock) == 48,
              "PlaceholderBlock must be 48 bytes");

constexpr const char *kPlaceholderShader = "surface_unlit";

using ViewRows = std::array<std::array<float, 4>, Program::ViewRows>;

// Where the view looks, and what of it a pixel shows (Program::tellsView).
ViewRows viewRowsOf(const PhMaterialRenderContext &ctx, bool hasDepth,
                    bool hasColor) {
  const Eigen::Matrix4d vp = ctx.viewProjection.toEigen().cast<double>();
  const Eigen::Matrix4d inverse = vp.inverse();
  const auto unproject = [&](double x, double y, double z) {
    const Eigen::Vector4d p = inverse * Eigen::Vector4d(x, y, z, 1.0);
    return Eigen::Vector3d(p.head<3>() / p.w());
  };
  const Eigen::Vector3d eye = ctx.cameraPosition.toEigen().cast<double>();
  const Eigen::Vector3d ahead =
      (unproject(0.0, 0.0, 1.0) - unproject(0.0, 0.0, 0.0)).normalized();
  const bool flat = vp.row(3).head<3>().norm() < 1e-6;
  const auto corner = [&](double x, double y) -> Eigen::Vector3d {
    const Eigen::Vector3d p = unproject(x, y, 0.5);
    const double metres = ahead.dot(p - eye);
    if (flat)
      return p - ahead * metres;
    return (p - eye) / metres;
  };
  const Eigen::Vector3d topLeft = corner(-1.0, 1.0);
  const auto row = [](const Eigen::Vector3d &xyz, double w) {
    return std::array<float, 4>{
        static_cast<float>(xyz.x()), static_cast<float>(xyz.y()),
        static_cast<float>(xyz.z()), static_cast<float>(w)};
  };
  return {
      row(ahead, -ahead.dot(eye)),
      {ctx.viewport.x(), ctx.viewport.y(), ctx.viewport.z(), ctx.viewport.w()},
      row(topLeft, flat ? 1.0 : 0.0),
      row(corner(1.0, 1.0) - topLeft, hasDepth ? 1.0 : 0.0),
      row(corner(-1.0, -1.0) - topLeft, hasColor ? 1.0 : 0.0)};
}

} // namespace

struct PhGraphMaterial3dResource::Impl {
  PhShaderGraphInputs inputs;

  // The shader of the draw being made (beginDraw): the graph may get another
  // at any moment. A draw's alone, under the GPU lock.
  std::shared_ptr<const Program> program;

  // What drawAs was last given.
  std::shared_ptr<const PhShaderGraphInputs::Given> like;
  PhVariant over;
};

PhGraphMaterial3dResource::PhGraphMaterial3dResource()
    : _impl(std::make_unique<Impl>()) {}
PhGraphMaterial3dResource::~PhGraphMaterial3dResource() = default;

PhRef<PhShaderGraphResource> PhGraphMaterial3dResource::graph() const {
  return std::dynamic_pointer_cast<PhShaderGraphResource>(
      _impl->inputs.graph());
}

void PhGraphMaterial3dResource::setGraph(PhRef<PhShaderGraphResource> graph) {
  if (!_impl->inputs.setGraph(graph.shared()))
    return;
  notifyPropertyChanged("graph");
  // What there is to set comes from the graph.
  notifyPropertyChanged("parameters");
  notifyPropertyChanged("textures");
  notifyPropertyChanged("luts");
}

const PhVariant &PhGraphMaterial3dResource::values() const {
  return _impl->inputs.values();
}

void PhGraphMaterial3dResource::setValues(const PhVariant &values) {
  _impl->inputs.setValues(values);
  notifyPropertyChanged("values");
}

void PhGraphMaterial3dResource::setValue(const std::string &name,
                                         const PhVariant &value) {
  _impl->inputs.setValue(name, value);
  notifyPropertyChanged("values");
}

PhGraphMaterial3dResource::Textures
PhGraphMaterial3dResource::textures() const {
  return _impl->inputs.textures();
}

void PhGraphMaterial3dResource::setTextures(const Textures &textures) {
  _impl->inputs.setTextures(textures);
  notifyPropertyChanged("textures");
}

void PhGraphMaterial3dResource::setTexture(
    const std::string &name, std::shared_ptr<PhTextureResource> texture) {
  _impl->inputs.setTexture(name, std::move(texture));
  notifyPropertyChanged("textures");
}

PhGraphMaterial3dResource::Luts PhGraphMaterial3dResource::luts() const {
  return _impl->inputs.luts();
}

void PhGraphMaterial3dResource::setLuts(const Luts &luts) {
  _impl->inputs.setLuts(luts);
  notifyPropertyChanged("luts");
}

void PhGraphMaterial3dResource::setLut(
    const std::string &name, std::shared_ptr<PhColorLutResource> lut) {
  _impl->inputs.setLut(name, std::move(lut));
  notifyPropertyChanged("luts");
}

bool PhGraphMaterial3dResource::hasLuts() const {
  return _impl->inputs.hasLuts();
}

PhVariant PhGraphMaterial3dResource::parameters() const {
  return _impl->inputs.parameters();
}

bool PhGraphMaterial3dResource::drawAs(const PhGraphMaterial3dResource &other,
                                       const PhVariant &values) {
  setRenderOrder(other.renderOrder());
  setDoubleSided(other.doubleSided());
  setTransparent(other.transparent());
  setAdditive(other.additive());
  setAlphaCutoff(other.alphaCutoff());
  using Members = std::map<std::string, PhVariant>;
  auto like = other._impl->inputs.given();
  const bool isAnother = _impl->like != like;
  // A setter makes another map (PhShaderGraphInputs::setValues).
  if (!isAnother && _impl->over.getAs<Members>() == values.getAs<Members>())
    return false;
  _impl->like = std::move(like);
  _impl->over = values;
  _impl->inputs.take(other._impl->inputs, values);
  return isAnother;
}

void PhGraphMaterial3dResource::beginDraw() {
  _impl->program = _impl->inputs.given()->program();
}

const char *PhGraphMaterial3dResource::fragmentShaderName() const {
  return _impl->program ? _impl->program->shader.c_str() : kPlaceholderShader;
}

bool PhGraphMaterial3dResource::movesVertices() const {
  return _impl->program && _impl->program->offset;
}

const char *PhGraphMaterial3dResource::vertexShaderName() const {
  if (movesVertices())
    return _impl->program->offset.shader.c_str();
  const bool tellsObject = _impl->program && _impl->program->tellsObject;
  if (takesSecondTexCoords())
    return tellsObject ? PhVertexOffset::kStillObjectSecond
                       : PhVertexOffset::kStillSecond;
  return tellsObject ? kObjectVertexShader
                     : PhSurfaceMaterial3dResource::vertexShaderName();
}

bool PhGraphMaterial3dResource::takesSecondTexCoords() const {
  return _impl->program && _impl->program->tellsSecondUv;
}

uint32_t PhGraphMaterial3dResource::vertexUniformBufferCount() const {
  return movesVertices() ? 2 : 1;
}

uint32_t PhGraphMaterial3dResource::vertexSamplerCount() const {
  return movesVertices()
             ? static_cast<uint32_t>(_impl->program->offset.textures)
             : 0;
}

bool PhGraphMaterial3dResource::usesLighting() const {
  return _impl->program && Program::isLit(_impl->program->shading);
}

uint32_t PhGraphMaterial3dResource::environmentSamplerSlot() const {
  if (!_impl->program)
    return 0;
  return static_cast<uint32_t>(_impl->program->textures.size() +
                               _impl->program->reads.behind());
}

uint32_t PhGraphMaterial3dResource::fragmentSamplerCount() const {
  if (!_impl->program)
    return 1;
  // Irradiance, reflection, shadows, cookies and the view's occlusion.
  return environmentSamplerSlot() + (usesLighting() ? 5u : 0u);
}

void PhGraphMaterial3dResource::bindParameters(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx) {
  const auto &program = _impl->program;
  if (!program) {
    bindTexture(cb, 0, nullptr);
    PlaceholderBlock block{};
    block.baseColor[0] = 0.8f;
    block.baseColor[1] = 0.2f;
    block.baseColor[2] = 0.8f;
    block.baseColor[3] = 1.0f;
    cb.pushFragmentUniformData(
        0,
        PhByteArray(reinterpret_cast<const uint8_t *>(&block), sizeof(block)));
    return;
  }

  const auto given = _impl->inputs.given();
  for (uint32_t slot = 0; slot < program->textures.size(); ++slot)
    bindTexture(cb, slot, given->texture(program->textures[slot]));
  auto block =
      blockOf(*program, *given, ctx.cameraPosition, ctx.time, ctx.facing());
  PhGpuSampler *const depthSampler = program->reads.depth && ctx.sceneDepth
                                         ? PhSceneDepth::sampler()
                                         : nullptr;
  PhGpuSampler *const colorSampler = program->reads.color && ctx.sceneColor
                                         ? PhSceneColor::sampler()
                                         : nullptr;
  PhGpuSampler *const givenSampler =
      program->reads.given && ctx.given ? PhSceneDepth::sampler() : nullptr;
  auto slot = static_cast<uint32_t>(program->textures.size());
  const auto bindBehind = [&](PhGpuTexture *there, PhGpuSampler *sampler) {
    if (sampler)
      cb.bindFragmentSampler(slot, *there, *sampler);
    else
      bindTexture(cb, slot, nullptr);
    ++slot;
  };
  if (program->reads.depth)
    bindBehind(ctx.sceneDepth, depthSampler);
  if (program->reads.color)
    bindBehind(ctx.sceneColor, colorSampler);
  if (program->reads.given)
    bindBehind(ctx.given, givenSampler);
  const auto append = [&block](const auto &rows) {
    const auto *bytes = reinterpret_cast<const uint8_t *>(&rows);
    block.insert(block.end(), bytes, bytes + sizeof(rows));
  };
  if (program->tellsView) {
    const ViewRows rows =
        viewRowsOf(ctx, depthSampler != nullptr, colorSampler != nullptr);
    append(rows);
  }
  if (program->transmits || program->scatters) {
    // Those of the metres are in the view's already: the last has the flags.
    float rows[Program::SpotRows][4]{};
    const bool isKnown = ctx.spotRows(rows);
    rows[3][0] = givenSampler ? 1.0f : 0.0f;
    rows[3][1] = transparent() ? 1.0f : 0.0f;
    rows[3][2] = additive() ? 0.0f : 1.0f;
    rows[3][3] = isKnown ? 1.0f : 0.0f;
    append(rows);
  }
  cb.pushFragmentUniformData(0, PhByteArray(block.data(), block.size()));
}

void PhGraphMaterial3dResource::bindVertexParameters(
    PhGpuCommandBuffer &cb, const PhMaterialRenderContext &ctx) {
  const auto &program = _impl->program;
  if (!movesVertices())
    return;
  const auto given = _impl->inputs.given();
  for (uint32_t slot = 0; slot < program->offset.textures; ++slot)
    bindVertexTexture(cb, slot, given->texture(program->textures[slot]));
  const auto block = blockOf(*program, *given, ctx.cameraPosition, ctx.time);
  cb.pushVertexUniformData(1, PhByteArray(block.data(), block.size()));
}

std::vector<uint8_t>
PhGraphMaterial3dResource::blockOf(const PhShaderGraphProgram &program,
                                   const PhShaderGraphInputs::Given &given,
                                   const PhVector3f &camera, double time,
                                   float facing) const {
  GraphMaterialBlock head{};
  head.camera[0] = camera.x();
  head.camera[1] = camera.y();
  head.camera[2] = camera.z();
  head.camera[3] = PhShaderGraphInputs::shaderTime(time);
  head.params[0] = alphaCutoff();
  head.params[1] = facing;
  for (uint32_t slot = 0; slot < program.textures.size(); ++slot) {
    const auto texture = given.texture(program.textures[slot]);
    if (texture && texture->isGpuReady())
      head.textures[0] |= 1 << slot;
    if (bindsLinearLight(texture))
      head.textures[1] |= 1 << slot;
  }

  const auto values = given.valuesFor(program);
  const size_t valueBytes = values.size() * sizeof(values[0]);
  std::vector<uint8_t> block(sizeof(head) + valueBytes);
  std::memcpy(block.data(), &head, sizeof(head));
  if (valueBytes > 0)
    std::memcpy(block.data() + sizeof(head), values.data(), valueBytes);
  return block;
}

std::unique_ptr<const PhVertexOffset>
PhGraphMaterial3dResource::vertexOffset(double time) const {
  const auto given = _impl->inputs.given();
  const auto program = given->program();
  if (!program || !program->offset)
    return nullptr;
  auto offset = std::make_unique<PhVertexOffset>();
  offset->shader = program->offset.shader;
  offset->secondTexCoords = program->tellsSecondUv;
  // No time where it reads none: nobody has to draw it again as that goes by.
  offset->parameters = blockOf(*program, *given, PhVector3f::Zero(),
                               program->offset.usesTime ? time : 0.0);
  for (size_t slot = 0; slot < program->offset.textures; ++slot)
    offset->textures.push_back(given->texture(program->textures[slot]));
  offset->reach = program->offset.reach;
  return offset;
}

std::unique_ptr<const PhCutoutShader>
PhGraphMaterial3dResource::cutoutShader(double time) const {
  // A blended surface casts a solid shadow, as those of the other materials do.
  if (alphaCutoff() <= 0.0f || isTransparent())
    return nullptr;
  return opacityShader(time);
}

std::unique_ptr<const PhCutoutShader>
PhGraphMaterial3dResource::shareShader(double time, const ShareOf &of) const {
  const bool isWhole = !transparent() && !additive();
  if (!isTransparent() || (isWhole && alphaCutoff() <= 0.0f))
    return nullptr;
  auto shader = opacityShader(time);
  if (!shader)
    return nullptr;
  // phGraphIsThere's.
  GraphMaterialBlock head;
  std::memcpy(&head, shader->parameters.data(), sizeof(head));
  head.params[2] = static_cast<float>(of.picture);
  head.params[3] = static_cast<float>(1 | (isWhole ? 2 : 0) |
                                      (doubleSided() || of.bothSides ? 0 : 4) |
                                      (of.mirrored ? 8 : 0));
  head.textures[2] = static_cast<int32_t>(of.number);
  std::memcpy(shader->parameters.data(), &head, sizeof(head));
  return shader;
}

std::unique_ptr<PhCutoutShader>
PhGraphMaterial3dResource::opacityShader(double time) const {
  const auto given = _impl->inputs.given();
  const auto program = given->program();
  if (!program || !program->cutout)
    return nullptr;
  auto cutout = std::make_unique<PhCutoutShader>();
  cutout->shader = program->cutout.shader;
  if (const auto offset = vertexOffset(time)) {
    cutout->vertices = *offset;
  } else {
    const bool second = program->tellsSecondUv;
    cutout->vertices.secondTexCoords = second;
    cutout->vertices.shader =
        program->tellsObject
            ? (second ? PhVertexOffset::kStillObjectSecond
                      : PhVertexOffset::kStillObject)
            : (second ? PhVertexOffset::kStillSecond : PhVertexOffset::kStill);
  }
  cutout->parameters = blockOf(*program, *given, PhVector3f::Zero(),
                               program->cutout.usesTime ? time : 0.0);
  for (size_t slot = 0; slot < program->cutout.textures; ++slot)
    cutout->textures.push_back(given->texture(program->textures[slot]));
  return cutout;
}

float PhGraphMaterial3dResource::vertexReach() const {
  const auto program = _impl->inputs.given()->program();
  return program && program->offset ? program->offset.reach : 0.0f;
}

// Of the program there is now, not of the one the last draw was made with.
bool PhGraphMaterial3dResource::staysOnMesh() const {
  const auto program = _impl->inputs.given()->program();
  return program && !program->offset;
}

// What only adds its light has nothing to replace.
bool PhGraphMaterial3dResource::replacesWhatIsBehind() const {
  if (additive())
    return false;
  const auto program = _impl->inputs.given()->program();
  return program && program->transmits;
}

bool PhGraphMaterial3dResource::isTransparent() const {
  return PhSurfaceMaterial3dResource::isTransparent() || replacesWhatIsBehind();
}

bool PhGraphMaterial3dResource::scattersLight() const {
  const auto program = _impl->inputs.given()->program();
  return program && program->scatters && !isTransparent();
}

bool PhGraphMaterial3dResource::readsSceneDepth() const {
  const auto program = _impl->inputs.given()->program();
  return program && program->reads.depth;
}

bool PhGraphMaterial3dResource::readsSceneColor() const {
  const auto program = _impl->inputs.given()->program();
  return program && program->reads.color;
}

void PhGraphMaterial3dResource::bindSubmesh(PhGpuCommandBuffer &cb) {
  if (!_impl->program || _impl->program->textures.empty())
    return;
  bindTexture(cb, 0,
              _impl->inputs.given()->texture(_impl->program->textures[0]));
}

bool PhGraphMaterial3dResource::hasLiveTexture() const {
  return _impl->inputs.given()->isLive();
}

void PhGraphMaterial3dResource::updateTextures() {
  _impl->inputs.given()->updateTextures();
}

PH_REGISTRATION {
  PhType<PhGraphMaterial3dResource>("GraphMaterial3dResource")
      .module("Resource")
      .typeMeta(PhMeta::Description,
                "A material drawn with a shader graph of the project: the "
                "graph says how the surface looks, the material sets the "
                "values and textures the graph names.")
      .constructor<>()
      .base<PhSurfaceMaterial3dResource>()
      .property("graph", &PhGraphMaterial3dResource::graph,
                &PhGraphMaterial3dResource::setGraph)
      .meta(PhMeta::Description, "The shader graph it is drawn with.")
      .property("values", &PhGraphMaterial3dResource::values,
                &PhGraphMaterial3dResource::setValues)
      .meta(PhMeta::Widget, "parameters")
      .meta(PhMeta::WidgetSource, "parameters")
      .meta(PhMeta::Description,
            "An object by the names the graph gives its values: a number, or "
            "a list of them for a vector or a colour (linear, 0 to 1). One "
            "left out has the graph's own default.")
      .property("textures", &PhGraphMaterial3dResource::textures,
                &PhGraphMaterial3dResource::setTextures)
      .meta(PhMeta::PictureUse, "Any")
      .meta(PhMeta::Description,
            "The textures the graph names, by those names.")
      .property("luts", &PhGraphMaterial3dResource::luts,
                &PhGraphMaterial3dResource::setLuts)
      .meta(PhMeta::EditorVisibleWhen, "hasLuts")
      .meta(PhMeta::Description,
            "The colour lookup tables the graph names, by those names.")
      .readOnlyProperty("hasLuts", &PhGraphMaterial3dResource::hasLuts)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .readOnlyProperty("parameters", &PhGraphMaterial3dResource::parameters)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The values the graph has: a list of {name, type, description, "
            "default}.")
      .method("setValue", &PhGraphMaterial3dResource::setValue)
      .params({"name", "value"})
      .meta(PhMeta::Description,
            "Set one value; no value is the graph's own default again.")
      .method("setTexture", &PhGraphMaterial3dResource::setTexture)
      .params({"name", "texture"})
      .method("setLut", &PhGraphMaterial3dResource::setLut)
      .params({"name", "lut"});
}
