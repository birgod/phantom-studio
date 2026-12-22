#include "resource/3d/PhGraphMaterial3dResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhSnapshot.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/graph/PhShaderGraphResource.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace {

using Members = std::map<std::string, PhVariant>;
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

// One clock for every material, so that those of one graph move together.
float shaderTime() {
  static const auto start = std::chrono::steady_clock::now();
  const double seconds =
      std::chrono::duration<double>(std::chrono::steady_clock::now() - start)
          .count();
  // Kept small enough for a float to tell frames apart.
  return static_cast<float>(std::fmod(seconds, 3600.0));
}

// What a draw reads, written by the setters on the engine's thread. ⚠️ A setter
// that writes here calls publish(), or the change is never drawn.
struct GraphMaterialParams {
  PhRef<PhShaderGraphResource> graph;
  // The numbers of each value given.
  std::map<std::string, std::vector<float>> values;
  PhGraphMaterial3dResource::Textures textures;

  std::shared_ptr<PhTextureResource> texture(const std::string &name) const {
    const auto found = textures.find(name);
    return found == textures.end() ? nullptr : found->second;
  }
};

std::vector<float> numbersOf(const PhVariant &value) {
  if (value.isNumeric())
    return {static_cast<float>(value.toDouble())};
  std::vector<float> numbers;
  if (const auto list = value.getAs<std::vector<PhVariant>>())
    for (const PhVariant &number : *list)
      numbers.push_back(
          number.isNumeric() ? static_cast<float>(number.toDouble()) : 0.0f);
  return numbers;
}

} // namespace

struct PhGraphMaterial3dResource::Impl : GraphMaterialParams {
  PhVariant given = PhVariant(std::make_shared<Members>());

  // The values as of the last setter, replaced whole: a draw on a scene's
  // thread reads one version from start to end.
  PhSnapshot<GraphMaterialParams> drawn{
      std::make_shared<const GraphMaterialParams>()};
  void publish() {
    drawn.set(std::make_shared<const GraphMaterialParams>(
        static_cast<const GraphMaterialParams &>(*this)));
  }

  // The shader of the draw being made (beginDraw): the graph may get another
  // at any moment. A draw's alone, under the GPU lock.
  std::shared_ptr<const Program> program;
};

PhGraphMaterial3dResource::PhGraphMaterial3dResource()
    : _impl(std::make_unique<Impl>()) {}
PhGraphMaterial3dResource::~PhGraphMaterial3dResource() = default;

PhRef<PhShaderGraphResource> PhGraphMaterial3dResource::graph() const {
  return _impl->graph.shared();
}

void PhGraphMaterial3dResource::setGraph(PhRef<PhShaderGraphResource> graph) {
  if (_impl->graph.shared() == graph.shared())
    return;
  _impl->graph = graph.shared();
  _impl->publish();
  notifyPropertyChanged("graph");
  // What there is to set comes from the graph.
  notifyPropertyChanged("parameters");
  notifyPropertyChanged("textures");
}

const PhVariant &PhGraphMaterial3dResource::values() const {
  return _impl->given;
}

void PhGraphMaterial3dResource::setValues(const PhVariant &values) {
  const auto members = values.getAs<Members>();
  _impl->given =
      PhVariant(std::make_shared<Members>(members ? *members : Members()));
  _impl->values.clear();
  if (members)
    for (const auto &[name, value] : *members)
      if (auto numbers = numbersOf(value); !numbers.empty())
        _impl->values[name] = std::move(numbers);
  _impl->publish();
  notifyPropertyChanged("values");
}

void PhGraphMaterial3dResource::setValue(const std::string &name,
                                         const PhVariant &value) {
  Members members;
  if (const auto given = _impl->given.getAs<Members>())
    members = *given;
  if (value.isValid() && !value.isNull())
    members[name] = value;
  else
    members.erase(name);
  setValues(PhVariant(std::make_shared<Members>(std::move(members))));
}

PhGraphMaterial3dResource::Textures
PhGraphMaterial3dResource::textures() const {
  Textures textures = _impl->textures;
  if (const auto graph = _impl->graph.shared())
    if (const auto program = graph->program())
      for (const auto &parameter : program->textures)
        textures.try_emplace(parameter.name);
  return textures;
}

void PhGraphMaterial3dResource::setTextures(const Textures &textures) {
  _impl->textures = textures;
  std::erase_if(_impl->textures,
                [](const auto &entry) { return !entry.second; });
  _impl->publish();
  notifyPropertyChanged("textures");
}

void PhGraphMaterial3dResource::setTexture(
    const std::string &name, std::shared_ptr<PhTextureResource> texture) {
  Textures textures = _impl->textures;
  textures[name] = std::move(texture);
  setTextures(textures);
}

PhVariant PhGraphMaterial3dResource::parameters() const {
  if (const auto graph = _impl->graph.shared())
    return graph->parameters();
  return PhVariant(std::make_shared<std::vector<PhVariant>>());
}

void PhGraphMaterial3dResource::beginDraw() {
  const auto graph = _impl->drawn.get()->graph.shared();
  _impl->program = graph ? graph->program() : nullptr;
}

const char *PhGraphMaterial3dResource::fragmentShaderName() const {
  return _impl->program ? _impl->program->shader.c_str() : kPlaceholderShader;
}

bool PhGraphMaterial3dResource::usesLighting() const {
  return _impl->program && _impl->program->shading == Program::Shading::Pbr;
}

uint32_t PhGraphMaterial3dResource::environmentSamplerSlot() const {
  return _impl->program ? static_cast<uint32_t>(_impl->program->textures.size())
                        : 0u;
}

uint32_t PhGraphMaterial3dResource::fragmentSamplerCount() const {
  if (!_impl->program)
    return 1;
  // Irradiance, reflection, shadows and cookies.
  return environmentSamplerSlot() + (usesLighting() ? 4u : 0u);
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

  const auto p = _impl->drawn.get();
  GraphMaterialBlock head{};
  head.camera[0] = ctx.cameraPosition.x();
  head.camera[1] = ctx.cameraPosition.y();
  head.camera[2] = ctx.cameraPosition.z();
  head.camera[3] = shaderTime();
  head.params[0] = alphaCutoff();
  for (uint32_t slot = 0; slot < program->textures.size(); ++slot) {
    const auto texture = p->texture(program->textures[slot].name);
    bindTexture(cb, slot, texture);
    if (texture && texture->isGpuReady())
      head.textures[0] |= 1 << slot;
    if (bindsLinearLight(texture))
      head.textures[1] |= 1 << slot;
  }

  // Four numbers a value, whatever it is: std140 leaves no choice for most, and
  // one layout is one thing to agree on.
  std::vector<uint8_t> block(sizeof(head) +
                             program->values.size() * sizeof(float[4]));
  std::memcpy(block.data(), &head, sizeof(head));
  for (size_t i = 0; i < program->values.size(); ++i) {
    const auto &parameter = program->values[i];
    std::array<float, 4> value = parameter.value;
    if (const auto given = p->values.find(parameter.name);
        given != p->values.end())
      std::copy_n(given->second.begin(),
                  std::min(given->second.size(), value.size()), value.begin());
    std::memcpy(block.data() + sizeof(head) + i * sizeof(value), value.data(),
                sizeof(value));
  }
  cb.pushFragmentUniformData(0, PhByteArray(block.data(), block.size()));
}

void PhGraphMaterial3dResource::bindSubmesh(PhGpuCommandBuffer &cb) {
  if (!_impl->program || _impl->program->textures.empty())
    return;
  bindTexture(cb, 0,
              _impl->drawn.get()->texture(_impl->program->textures[0].name));
}

bool PhGraphMaterial3dResource::hasLiveTexture() const {
  const auto p = _impl->drawn.get();
  if (const auto graph = p->graph.shared())
    if (const auto program = graph->program(); program && program->usesTime)
      return true;
  return std::ranges::any_of(p->textures, [](const auto &entry) {
    return entry.second && entry.second->isLive();
  });
}

void PhGraphMaterial3dResource::updateTextures() {
  const auto p = _impl->drawn.get();
  for (const auto &[name, texture] : p->textures)
    if (texture)
      texture->update();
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
      .meta(PhMeta::Description,
            "The textures the graph names, by those names.")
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
      .params({"name", "texture"});
}
