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
#include "math/PhExpression.hpp"
#include "render/PhGraphMaterial2d.hpp"
#include "render/PhShapeRenderer2d.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <ctime>
#include <map>
#include <mutex>
#include <optional>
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

// `whole`, less the pass's divisor, or the most there can be of the same shape.
Form formOf(const Pass &pass, const PhVector2f &whole) {
  const float wide = std::max(whole.x(), 1.0f);
  const float high = std::max(whole.y(), 1.0f);
  const float scale = std::min(1.0f, kLargestSide / std::max(wide, high)) /
                      static_cast<float>(std::max(pass.divisor, 1));
  const auto side = [&](float length) {
    return static_cast<uint32_t>(std::max(std::lround(length * scale), 1L));
  };
  return {side(wide), side(high), formatOf(pass), pass.mipmaps};
}

// How large a pass says it is (PhShaderGraphPass::width), read once.
struct Size {
  PhExpression width;
  PhExpression height;
  explicit Size(const Pass &pass) : width(pass.width), height(pass.height) {}
};

// `layer` for each length the pass says nothing of, or nothing that is one.
PhVector2f sizeOf(const Pass &pass, const Size &size,
                  const PhGraphMaterial2d &material) {
  const auto &parameters = material.program()->values;
  const auto lengthOf = [&](const std::string &text,
                            const PhExpression &formula, float otherwise) {
    if (text.empty() || !formula.references().empty())
      return otherwise;
    const auto values = material.values();
    std::vector<PhExpressionValue> given;
    for (const std::string &name : formula.names()) {
      double value = 0.0;
      if (name == "WIDTH")
        value = material.size.x();
      else if (name == "HEIGHT")
        value = material.size.y();
      else if (const auto it = std::ranges::find(parameters, name,
                                                 &PhShaderGraphParameter::name);
               it != parameters.end())
        value = values[static_cast<size_t>(it - parameters.begin())][0];
      given.emplace_back(value);
    }
    const auto length = formula.evaluate(given);
    return length && std::isfinite(length->v[0])
               ? static_cast<float>(std::clamp(length->v[0], 1.0, 16384.0))
               : otherwise;
  };
  return {lengthOf(pass.width, size.width, material.size.x()),
          lengthOf(pass.height, size.height, material.size.y())};
}

std::tm localTime(std::time_t moment) {
  std::tm local{};
#ifdef PH_PLATFORM_WINDOWS
  localtime_s(&local, &moment);
#else
  localtime_r(&moment, &local);
#endif
  return local;
}

// The most video memory the frames of one picture take. Of what would take more
// there are fewer, further apart, and they go back as far all the same.
constexpr uint64_t kMostHistoryBytes = uint64_t(1) << 30;

// The last frames of a pass, in the layers of one array, the oldest replaced by
// the next.
struct History {
  size_t pass = 0;
  Form form;
  uint32_t layers = 0;
  double interval = 0.0; // between two that are kept, at least
  // Null when there is no memory for it.
  std::unique_ptr<PhGpuTexture> texture;

  std::vector<double> moments; // by layer; none before it is made
  uint32_t newest = 0;
  uint32_t count = 0;
  double due = 0.0; // when the next is one to keep

  bool isLike(const History &other) const {
    return pass == other.pass && form == other.form && layers == other.layers &&
           interval == other.interval;
  }

  void forget() { count = 0; }

  // The layer for the frame of `moment`. What was the last one is there for the
  // time being, however many frames there are: it is replaced by the next until
  // one is due.
  uint32_t place(double moment) {
    // A frame is never quite when it should be.
    const bool isDue = count == 0 || moment >= due - 0.25 * interval;
    if (isDue) {
      newest = count == 0 ? 0 : (newest + 1) % layers;
      due = count == 0 ? moment + interval
                       : std::max(due + interval, moment + 0.5 * interval);
      count = std::min(count + 1, layers);
    }
    moments[newest] = moment;
    return newest;
  }
};

// What there is to be, with no texture yet. `wide`: the picture may be brighter
// than the white of a screen.
History historyOf(const PhShaderGraphProgram &program,
                  const PhShaderGraphHistory &wanted, const PhVector2f &layer,
                  bool wide) {
  Pass like = program.passes[wanted.pass];
  like.divisor = std::max(like.divisor, wanted.divisor);
  History history{.pass = wanted.pass, .form = formOf(like, layer)};
  history.form.mipmaps = false;
  // As fine as what a screen shows; the passes have more to work with.
  if (!like.data && !wide)
    history.form.format = PhGpuTextureFormat::RGBA8;
  const uint64_t bytes = uint64_t(history.form.width) * history.form.height *
                         phTexelBytes(history.form.format);
  history.layers = static_cast<uint32_t>(std::clamp<uint64_t>(
      kMostHistoryBytes / bytes, 3, static_cast<uint64_t>(wanted.frames) + 2));
  history.interval = static_cast<double>(wanted.seconds) / (history.layers - 2);
  return history;
}

std::unique_ptr<PhGpuTexture> makeLayers(PhGpuDevice &device, const Form &form,
                                         uint32_t layers) {
  auto texture = device.newTexture();
  texture->setType(PhGpuTextureType::Texture2DArray);
  texture->setFormat(form.format);
  texture->setUsage(PhGpuTextureUsage::ColorTarget |
                    PhGpuTextureUsage::Sampler);
  texture->setSize(form.width, form.height, layers);
  texture->setMipLevels(1);
  return texture->create() ? std::move(texture) : nullptr;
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
    // Of a kept pass, which it is alone in: the frame before's.
    std::unique_ptr<PhGpuTexture> before;
    bool kept = false;
  };
  std::vector<Target> targets;
  std::vector<size_t> targetOf; // by pass
  std::vector<Pass> passes;     // what they were made for
  std::vector<Size> sizes;      // of those
  // How large each is at the moment, and which of them is being drawn.
  std::vector<PhVector2f> wholes;
  std::optional<size_t> drawing;
  // Of the one last drawn; 0 has none before it.
  uint32_t frame = 0;
  bool drawn = false;
  // Whether `before` holds a frame.
  bool hasBefore = false;
  std::vector<History> histories; // of the program's
  // Of the frame last drawn, in seconds since the first. The frames' own time,
  // not the scene's: that may leap, and go back.
  double moment = 0.0;

  std::unique_ptr<PhGpuSampler> sampler;
  // Stand in for a texture that is not there, and for a frame that was not.
  std::unique_ptr<PhGpuTexture> white;
  std::unique_ptr<PhGpuTexture> nothing;
  std::unique_ptr<PhGpuTexture> noHistory;

  bool ensure(const PhGraphMaterial2d &material);
  bool ensureHistories(const PhShaderGraphProgram &program,
                       const PhVector2f &layer, bool wide);
  void keepFrame(PhGpuCommandBuffer &cb);
  bool ensureShared(PhGpuDevice &device);
  PhGpuTexture *previous(size_t pass) const {
    return hasBefore ? targets[targetOf[pass]].before.get() : nothing.get();
  }
};

namespace {

std::unique_ptr<PhGpuTexture> makeTexel(PhGpuDevice &device, uint8_t value) {
  auto made = device.newTexture();
  made->setType(PhGpuTextureType::Texture2D);
  made->setFormat(PhGpuTextureFormat::RGBA8);
  made->setUsage(PhGpuTextureUsage::Sampler);
  made->setSize(1, 1);
  made->setMipLevels(1);
  if (!made->create())
    return nullptr;
  PhImage image(1, 1, PhImage::Format::RGBA8);
  image.fill(value, value, value, value);
  auto cb = device.acquireCommandBuffer();
  if (!cb || !cb->isValid())
    return nullptr;
  made->uploadFromImage(*cb, image);
  cb->submit();
  return made;
}

// Alike but for what the shaders say: the same graph with a number changed. A
// trail goes on through that; what another graph left would only be in its way.
bool sameShape(const std::vector<Pass> &a, const std::vector<Pass> &b) {
  return std::ranges::equal(a, b, [](const Pass &x, const Pass &y) {
    return x.reads == y.reads && x.divisor == y.divisor && x.width == y.width &&
           x.height == y.height && x.data == y.data && x.mipmaps == y.mipmaps &&
           x.kept == y.kept;
  });
}

} // namespace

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
  if (!white)
    white = makeTexel(device, 255);
  if (!nothing)
    nothing = makeTexel(device, 0);
  return white && nothing;
}

// Which texture each pass draws into: one of its form that no pass still to
// come reads, or another. What was kept of the frame before is dropped when it
// is of no use to these passes.
bool PhGraphPasses::Impl::ensure(const PhGraphMaterial2d &material) {
  const PhShaderGraphProgram &program = *material.program();
  PhGpuDevice *gpu = device();
  if (!gpu || !ensureShared(*gpu))
    return false;

  const size_t count = program.passes.size();
  if (!sameShape(passes, program.passes)) {
    drawn = false;
    hasBefore = false;
    sizes.clear();
  }
  passes = program.passes;
  if (sizes.empty())
    for (const Pass &pass : passes)
      sizes.emplace_back(pass);
  wholes.clear();
  for (size_t pass = 0; pass < count; ++pass)
    wholes.push_back(sizeOf(passes[pass], sizes[pass], material));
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
    const Form form = formOf(program.passes[pass], wholes[pass]);
    const bool kept = program.passes[pass].kept;
    size_t target = kept ? wanted.size() : 0;
    while (target < wanted.size() &&
           (wanted[target].kept || wanted[target].form != form ||
            readUntil[target] >= pass))
      ++target;
    if (target == wanted.size()) {
      wanted.push_back({.form = form, .kept = kept});
      readUntil.push_back(0);
    }
    readUntil[target] = lastRead[pass];
    assigned[pass] = target;
  }

  // Those there are already, by their form. The kept ones of passes of the same
  // shape are in the same order, so each finds its own.
  for (Target &target : wanted) {
    const auto old = std::ranges::find_if(targets, [&](const Target &had) {
      return had.texture && had.form == target.form && had.kept == target.kept;
    });
    if (old != targets.end()) {
      target.texture = std::move(old->texture);
      target.before = std::move(old->before);
    } else {
      target.texture = makeTexture(*gpu, target.form);
      if (target.kept) {
        target.before = makeTexture(*gpu, target.form);
        drawn = false;
        hasBefore = false;
      }
    }
    if (!target.texture || (target.kept && !target.before)) {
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

// Those there are already stay with their frames, when they are still what is
// wanted.
bool PhGraphPasses::Impl::ensureHistories(const PhShaderGraphProgram &program,
                                          const PhVector2f &layer, bool wide) {
  PhGpuDevice *gpu = device();
  if (!gpu)
    return false;
  if (!program.histories.empty() && !noHistory &&
      !(noHistory = makeLayers(*gpu, {}, 2)))
    return false;
  std::vector<History> wanted;
  for (const PhShaderGraphHistory &each : program.histories)
    wanted.push_back(historyOf(program, each, layer, wide));
  for (size_t i = 0; i < wanted.size(); ++i)
    if (i < histories.size() && histories[i].isLike(wanted[i]))
      wanted[i] = std::move(histories[i]);
  // What is of no use any more is let go of before there is more.
  histories = std::move(wanted);
  for (History &history : histories) {
    if (!history.moments.empty())
      continue;
    history.moments.resize(history.layers);
    history.texture = makeLayers(*gpu, history.form, history.layers);
    if (!history.texture)
      PH_LOG_ERROR("PhGraphPasses: no memory for {} frames of {}x{}",
                   history.layers, history.form.width, history.form.height);
  }
  return true;
}

// Puts the frame before this one with those before it.
void PhGraphPasses::Impl::keepFrame(PhGpuCommandBuffer &cb) {
  for (History &history : histories) {
    if (!history.texture)
      continue;
    PhGpuTexture &before = *targets[targetOf[history.pass]].before;
    // The level that is as small, if there is one.
    uint32_t level = 0;
    while (level + 1 < before.mipLevels() &&
           (before.width() >> (level + 1)) >= history.form.width)
      ++level;
    cb.blitToLayer(before, level, *history.texture, history.place(moment));
  }
}

PhGraphPasses::PhGraphPasses() : _impl(std::make_unique<Impl>()) {}
PhGraphPasses::~PhGraphPasses() = default;

PhGpuTexture *PhGraphPasses::texture(size_t index) const {
  return _impl->drawn && index < _impl->targetOf.size()
             ? _impl->targets[_impl->targetOf[index]].texture.get()
             : nullptr;
}

PhGpuSampler *PhGraphPasses::sampler() const { return _impl->sampler.get(); }

PhGpuTexture *PhGraphPasses::previous(size_t index) const {
  return _impl->drawn && index < _impl->targetOf.size() ? _impl->previous(index)
                                                        : nullptr;
}

size_t PhGraphPasses::textureCount() const {
  size_t count = 0;
  for (const Impl::Target &target : _impl->targets)
    count += target.kept ? 2 : 1;
  for (const History &history : _impl->histories)
    count += history.texture ? 1 : 0;
  return count;
}

PhGpuTexture *PhGraphPasses::history(size_t index) const {
  if (!_impl->drawn || index >= _impl->histories.size())
    return nullptr;
  const auto &texture = _impl->histories[index].texture;
  return texture ? texture.get() : _impl->noHistory.get();
}

void PhGraphPasses::describeHistory(size_t index,
                                    std::vector<float> &rows) const {
  const size_t start = rows.size();
  rows.resize(start + PhShaderGraphHistory::Rows * 4, 0.0f);
  if (index >= _impl->histories.size())
    return;
  const History &history = _impl->histories[index];
  rows[start] = static_cast<float>(history.newest);
  rows[start + 1] = static_cast<float>(history.count);
  rows[start + 2] = static_cast<float>(history.layers);
  for (uint32_t i = 0; i < history.count; ++i) {
    const uint32_t layer =
        (history.newest + history.layers - i) % history.layers;
    rows[start + 4 + i] =
        static_cast<float>(_impl->moment - history.moments[layer]);
  }
}

void PhGraphPasses::describeFrame(const PhVector2f &layer,
                                  std::vector<float> &rows) const {
  PhVector2f size = layer;
  if (_impl->drawing) {
    const Form &form = _impl->targets[_impl->targetOf[*_impl->drawing]].form;
    size = {static_cast<float>(form.width), static_cast<float>(form.height)};
  }
  const auto now = std::chrono::system_clock::now();
  const std::tm local = localTime(std::chrono::system_clock::to_time_t(now));
  const double part =
      std::chrono::duration<double>(now.time_since_epoch()).count();
  const double seconds = local.tm_hour * 3600.0 + local.tm_min * 60.0 +
                         local.tm_sec + (part - std::floor(part));
  for (const double number :
       {double(size.x()), double(size.y()), double(_impl->frame), seconds,
        local.tm_year + 1900.0, local.tm_mon + 1.0, double(local.tm_mday), 0.0})
    rows.push_back(static_cast<float>(number));
}

void PhGraphPasses::forget() {
  _impl->drawn = false;
  _impl->hasBefore = false;
}

bool PhGraphPasses::render(PhGpuCommandBuffer &cb,
                           const PhGraphMaterial2d &material,
                           const Picture &picture, bool nextFrame) {
  const PhShaderGraphProgram &program = *material.program();
  if (!_impl->ensure(material) ||
      !_impl->ensureHistories(program, material.size, material.pictureLinear)) {
    forget();
    return false;
  }
  if (!_impl->drawn)
    for (History &history : _impl->histories)
      history.forget();
  if (_impl->drawn && nextFrame) {
    for (Impl::Target &target : _impl->targets)
      if (target.kept)
        std::swap(target.texture, target.before);
    _impl->hasBefore = true;
    _impl->keepFrame(cb);
    _impl->moment += material.frameTime;
  }
  if (!_impl->hasBefore)
    _impl->frame = 0;
  else if (nextFrame)
    ++_impl->frame;
  // Until all are: what stops half way leaves no frame to go on from.
  const bool hadBefore = std::exchange(_impl->hasBefore, false);
  _impl->drawn = false;

  const bool hasPicture = picture.texture && picture.texture->isValid() &&
                          picture.sampler && picture.sampler->isValid();
  PhColorBlock2d colors = phColorBlock2d(
      hasPicture && phHoldsLinearLight(picture.texture->format()),
      /*targetLinear=*/false, /*multiplies=*/false,
      hasPicture && picture.premultiplied);
  if (hasPicture)
    colors.showPart(material.source, *picture.texture);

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
    for (const size_t read : pass.reads.previous)
      bind(hadBefore ? _impl->targets[_impl->targetOf[read]].before.get()
                     : _impl->nothing.get(),
           _impl->sampler.get());

    for (const size_t read : pass.reads.histories) {
      const auto &frames = _impl->histories[read].texture;
      bind(frames ? frames.get() : _impl->noHistory.get(),
           _impl->sampler.get());
    }

    _impl->drawing = index;
    cb.pushFragmentUniformData(
        0, material.block(pass.reads, 1.0f, hasPicture,
                          PhColor(1.0f, 1.0f, 1.0f, 1.0f), this));
    _impl->drawing.reset();
    cb.pushFragmentUniformData(
        1, PhByteArray(reinterpret_cast<const uint8_t *>(&colors),
                       sizeof(colors)));
    cb.draw(3);
    cb.endRenderPass();
    if (pass.mipmaps)
      cb.generateMipmaps(target);
  }
  _impl->drawn = true;
  _impl->hasBefore = hadBefore;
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
