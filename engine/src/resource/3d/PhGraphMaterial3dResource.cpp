#include "resource/3d/PhGraphMaterial3dResource.hpp"

#include "asset/PhAssetMeta.hpp"
#include "core/PhByteArray.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhShaderGraphInputs.hpp"
#include "resource/graph/PhShaderGraphResource.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <cstdint>
#include <cstring>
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

} // namespace

struct PhGraphMaterial3dResource::Impl {
  PhShaderGraphInputs inputs;

  // The shader of the draw being made (beginDraw): the graph may get another
  // at any moment. A draw's alone, under the GPU lock.
  std::shared_ptr<const Program> program;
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

PhVariant PhGraphMaterial3dResource::parameters() const {
  return _impl->inputs.parameters();
}

void PhGraphMaterial3dResource::beginDraw() {
  _impl->program = _impl->inputs.given()->program();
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
  GraphMaterialBlock head{};
  head.camera[0] = ctx.cameraPosition.x();
  head.camera[1] = ctx.cameraPosition.y();
  head.camera[2] = ctx.cameraPosition.z();
  head.camera[3] = PhShaderGraphInputs::shaderTime(ctx.time);
  head.params[0] = alphaCutoff();
  for (uint32_t slot = 0; slot < program->textures.size(); ++slot) {
    const auto texture = given->texture(program->textures[slot].name);
    bindTexture(cb, slot, texture);
    if (texture && texture->isGpuReady())
      head.textures[0] |= 1 << slot;
    if (bindsLinearLight(texture))
      head.textures[1] |= 1 << slot;
  }

  const auto values = given->valuesFor(*program);
  const size_t valueBytes = values.size() * sizeof(values[0]);
  std::vector<uint8_t> block(sizeof(head) + valueBytes);
  std::memcpy(block.data(), &head, sizeof(head));
  if (valueBytes > 0)
    std::memcpy(block.data() + sizeof(head), values.data(), valueBytes);
  cb.pushFragmentUniformData(0, PhByteArray(block.data(), block.size()));
}

void PhGraphMaterial3dResource::bindSubmesh(PhGpuCommandBuffer &cb) {
  if (!_impl->program || _impl->program->textures.empty())
    return;
  bindTexture(cb, 0,
              _impl->inputs.given()->texture(_impl->program->textures[0].name));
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
