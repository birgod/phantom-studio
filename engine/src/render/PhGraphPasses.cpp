#include "render/PhGraphPasses.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhColor.hpp"
#include "core/PhImage.hpp"
#include "core/PhLog.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "graph/PhShaderGraphCompiler.hpp"
#include "render/PhGraphMaterial2d.hpp"
#include "render/PhShapeRenderer2d.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <map>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

using Pass = PhShaderGraphPass;

// What every GPU the engine runs on can draw into.
constexpr float kLargestSide = 16384.0f;

PhGpuDevice *device() {
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  return gs ? gs->device() : nullptr;
}

PhGpuTextureFormat formatOf(const Pass &pass) {
  return pass.data ? PhGpuTextureFormat::RGBA32F : PhGpuTextureFormat::RGBA16F;
}

// A shader and its pipelines, by what they draw into: as PhShapeRenderer2d has
// them, let go of whole.
struct ShaderPipelines {
  std::shared_ptr<PhGpuShader> shader;
  std::map<PhGpuTextureFormat, std::shared_ptr<PhGpuPipeline>> pipelines;
};

// For the whole process. Dropped at device teardown, which it outlives.
struct PipelineCache {
  std::mutex mutex; // what the entries hold, too
  std::unordered_map<std::string, std::shared_ptr<ShaderPipelines>> shaders;
  PhGpuServer *teardownServer = nullptr;
};

PipelineCache &pipelineCache() {
  static PipelineCache cache;
  return cache;
}

std::shared_ptr<PhGpuShader> buildShader(PhGpuDevice &device,
                                         const Pass &pass) {
  std::shared_ptr<PhGpuShader> shader = device.newShader();
  if (!shader->loadVertexBytecodeFromFile("exe://shader/fullscreen.vert.spv") ||
      !shader->loadFragmentBytecodeFromFile(pass.shader + ".frag.spv")) {
    PH_LOG_ERROR("PhGraphPasses: failed to load {}", pass.shader);
    return nullptr;
  }
  shader->setVertexUniformBufferCount(0);
  shader->setFragmentSamplerCount(static_cast<uint32_t>(pass.reads.count()));
  // The graph's block, then the colour block (color2d.hlsli).
  shader->setFragmentUniformBufferCount(2);
  if (!shader->create() || !shader->isValid())
    return nullptr;
  return shader;
}

// Built outside the cache's lock, and held by whoever draws with it: both for
// the reasons PhShapeRenderer2d's are.
std::shared_ptr<PhGpuPipeline> pipelineFor(const Pass &pass) {
  auto *gs = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!gs || !gs->device())
    return nullptr;
  const PhGpuTextureFormat format = formatOf(pass);
  auto &cache = pipelineCache();
  std::shared_ptr<ShaderPipelines> made;
  std::shared_ptr<PhGpuShader> shader;
  {
    std::lock_guard lock(cache.mutex);
    auto &entry = cache.shaders[pass.shader];
    if (!entry)
      entry = std::make_shared<ShaderPipelines>();
    made = entry;
    if (auto it = made->pipelines.find(format); it != made->pipelines.end())
      return it->second;
    shader = made->shader;
    if (cache.teardownServer != gs) {
      cache.teardownServer = gs;
      gs->addDeviceTeardownHandler([] {
        auto &cache = pipelineCache();
        std::lock_guard lock(cache.mutex);
        cache.shaders.clear();
        cache.teardownServer = nullptr;
      });
    }
  }

  if (!shader)
    shader = buildShader(*gs->device(), pass);
  if (!shader)
    return nullptr;
  PhGpuGraphicsPipelineDesc desc;
  desc.shader = shader.get();
  desc.colorAttachmentFormats = {format};
  std::shared_ptr<PhGpuPipeline> pipeline = gs->device()->newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create()) {
    PH_LOG_ERROR("PhGraphPasses: pipeline create failed for {}", pass.shader);
    return nullptr;
  }

  std::lock_guard lock(cache.mutex);
  if (!made->shader)
    made->shader = std::move(shader);
  return made->pipelines.try_emplace(format, std::move(pipeline)).first->second;
}

// What a pass is drawn into.
struct Form {
  uint32_t width = 1;
  uint32_t height = 1;
  PhGpuTextureFormat format = PhGpuTextureFormat::RGBA16F;
  bool mipmaps = false;
  bool operator==(const Form &) const = default;
};

// The layer's own size, or the most there can be of the same shape.
Form formOf(const Pass &pass, const PhVector2f &layer) {
  const float wide = std::max(layer.x(), 1.0f);
  const float high = std::max(layer.y(), 1.0f);
  const float scale = std::min(1.0f, kLargestSide / std::max(wide, high)) /
                      static_cast<float>(std::max(pass.divisor, 1));
  const auto side = [&](float length) {
    return static_cast<uint32_t>(std::max(std::lround(length * scale), 1L));
  };
  return {side(wide), side(high), formatOf(pass), pass.mipmaps};
}

std::unique_ptr<PhGpuTexture> makeTexture(PhGpuDevice &device,
                                          const Form &form) {
  auto texture = device.newTexture();
  texture->setType(PhGpuTextureType::Texture2D);
  texture->setFormat(form.format);
  texture->setUsage(PhGpuTextureUsage::ColorTarget |
                    PhGpuTextureUsage::Sampler);
  texture->setSize(form.width, form.height);
  texture->setMipLevels(form.mipmaps ? static_cast<uint32_t>(std::bit_width(
                                           std::max(form.width, form.height)))
                                     : 1u);
  return texture->create() ? std::move(texture) : nullptr;
}

} // namespace

struct PhGraphPasses::Impl {
  struct Target {
    Form form;
    std::unique_ptr<PhGpuTexture> texture;
  };
  std::vector<Target> targets;
  std::vector<size_t> targetOf; // by pass
  bool drawn = false;

  std::unique_ptr<PhGpuSampler> sampler;
  // Stands in for a texture that is not there.
  std::unique_ptr<PhGpuTexture> white;

  bool ensure(const PhShaderGraphProgram &program, const PhVector2f &layer);
  bool ensureShared(PhGpuDevice &device);
};

bool PhGraphPasses::Impl::ensureShared(PhGpuDevice &device) {
  if (!sampler) {
    auto made = device.newSampler();
    made->setMinFilter(PhGpuSamplerFilter::Linear);
    made->setMagFilter(PhGpuSamplerFilter::Linear);
    made->setAddressModeU(PhGpuSamplerAddressMode::ClampToEdge);
    made->setAddressModeV(PhGpuSamplerAddressMode::ClampToEdge);
    made->setAddressModeW(PhGpuSamplerAddressMode::ClampToEdge);
    if (!made->create())
      return false;
    sampler = std::move(made);
  }
  if (!white) {
    auto made = device.newTexture();
    made->setType(PhGpuTextureType::Texture2D);
    made->setFormat(PhGpuTextureFormat::RGBA8);
    made->setUsage(PhGpuTextureUsage::Sampler);
    made->setSize(1, 1);
    made->setMipLevels(1);
    if (!made->create())
      return false;
    PhImage image(1, 1, PhImage::Format::RGBA8);
    image.fill(255, 255, 255, 255);
    auto cb = device.acquireCommandBuffer();
    if (!cb || !cb->isValid())
      return false;
    made->uploadFromImage(*cb, image);
    cb->submit();
    white = std::move(made);
  }
  return true;
}

// Which texture each pass draws into: one of its form that no pass still to
// come reads, or another.
bool PhGraphPasses::Impl::ensure(const PhShaderGraphProgram &program,
                                 const PhVector2f &layer) {
  PhGpuDevice *gpu = device();
  if (!gpu || !ensureShared(*gpu))
    return false;

  const size_t count = program.passes.size();
  std::vector<size_t> lastRead(count, 0);
  for (size_t reader = 0; reader < count; ++reader)
    for (const size_t read : program.passes[reader].reads.passes)
      lastRead[read] = reader;
  for (const size_t read : program.reads.passes)
    lastRead[read] = count;

  std::vector<Target> wanted;
  std::vector<size_t> readUntil; // by target
  std::vector<size_t> assigned(count);
  for (size_t pass = 0; pass < count; ++pass) {
    const Form form = formOf(program.passes[pass], layer);
    size_t target = 0;
    while (target < wanted.size() &&
           (wanted[target].form != form || readUntil[target] >= pass))
      ++target;
    if (target == wanted.size()) {
      wanted.push_back({form, nullptr});
      readUntil.push_back(0);
    }
    readUntil[target] = lastRead[pass];
    assigned[pass] = target;
  }

  // Those there are already, by their form.
  for (Target &target : wanted) {
    const auto kept = std::ranges::find_if(targets, [&](const Target &old) {
      return old.texture && old.form == target.form;
    });
    target.texture = kept != targets.end() ? std::move(kept->texture)
                                           : makeTexture(*gpu, target.form);
    if (!target.texture) {
      PH_LOG_ERROR("PhGraphPasses: no {}x{} texture for a pass",
                   target.form.width, target.form.height);
      targets.clear();
      return false;
    }
  }
  targets = std::move(wanted);
  targetOf = std::move(assigned);
  return true;
}

PhGraphPasses::PhGraphPasses() : _impl(std::make_unique<Impl>()) {}
PhGraphPasses::~PhGraphPasses() = default;

PhGpuTexture *PhGraphPasses::texture(size_t index) const {
  return _impl->drawn && index < _impl->targetOf.size()
             ? _impl->targets[_impl->targetOf[index]].texture.get()
             : nullptr;
}

PhGpuSampler *PhGraphPasses::sampler() const { return _impl->sampler.get(); }

size_t PhGraphPasses::textureCount() const { return _impl->targets.size(); }

bool PhGraphPasses::render(PhGpuCommandBuffer &cb,
                           const PhGraphMaterial2d &material,
                           const Picture &picture) {
  _impl->drawn = false;
  const PhShaderGraphProgram &program = *material.program();
  if (!_impl->ensure(program, material.size))
    return false;

  const bool hasPicture = picture.texture && picture.texture->isValid() &&
                          picture.sampler && picture.sampler->isValid();
  const PhColorBlock2d colors = phColorBlock2d(
      hasPicture && phHoldsLinearLight(picture.texture->format()),
      /*targetLinear=*/false, /*multiplies=*/false,
      hasPicture && picture.premultiplied);

  for (size_t index = 0; index < program.passes.size(); ++index) {
    const Pass &pass = program.passes[index];
    const auto pipeline = pipelineFor(pass);
    if (!pipeline)
      return false;
    PhGpuTexture &target = *_impl->targets[_impl->targetOf[index]].texture;

    PhGpuColorTargetInfo color;
    color.texture = &target;
    color.clear = true;
    color.clearColor = target.clearColor();
    color.store = true;
    if (!cb.beginRenderPass(&color, 1, nullptr))
      return false;
    cb.bindGraphicsPipeline(*pipeline);

    uint32_t slot = 0;
    const auto bind = [&](PhGpuTexture *texture, PhGpuSampler *sampler) {
      if (!texture || !texture->isValid() || !sampler || !sampler->isValid()) {
        texture = _impl->white.get();
        sampler = _impl->sampler.get();
      }
      cb.bindFragmentSampler(slot++, *texture, *sampler);
    };
    if (pass.reads.picture)
      bind(picture.texture, picture.sampler);
    for (const size_t read : pass.reads.textures) {
      const auto texture = material.texture(read);
      bind(texture ? texture->gpuTexture() : nullptr,
           texture ? texture->gpuSampler() : nullptr);
    }
    for (const size_t read : pass.reads.passes)
      bind(_impl->targets[_impl->targetOf[read]].texture.get(),
           _impl->sampler.get());

    cb.pushFragmentUniformData(0,
                               material.block(pass.reads, 1.0f, hasPicture,
                                              PhColor(1.0f, 1.0f, 1.0f, 1.0f)));
    cb.pushFragmentUniformData(
        1, PhByteArray(reinterpret_cast<const uint8_t *>(&colors),
                       sizeof(colors)));
    cb.draw(3);
    cb.endRenderPass();
    if (pass.mipmaps)
      cb.generateMipmaps(target);
  }
  _impl->drawn = true;
  return true;
}

bool PhGraphPasses::prepare(const PhShaderGraphProgram &program) {
  return std::ranges::all_of(program.passes, [](const Pass &pass) {
    return pipelineFor(pass) != nullptr;
  });
}

void PhGraphPasses::drop(const std::string &shader) {
  // Freed after the lock: the last of a pipeline is a call into the GPU.
  std::shared_ptr<ShaderPipelines> dropped;
  auto &cache = pipelineCache();
  std::lock_guard lock(cache.mutex);
  if (auto it = cache.shaders.find(shader); it != cache.shaders.end()) {
    dropped = std::move(it->second);
    cache.shaders.erase(it);
  }
}
