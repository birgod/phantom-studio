#include "render/PhVectorRenderer2d.hpp"

#include "PhEngine.hpp"
#include "core/PhByteArray.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhLog.hpp"
#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuPipeline.hpp"
#include "gpu/PhGpuSampler.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuShader.hpp"
#include "render/PhVectorCanvas2d.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <map>
#include <mutex>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {

using Canvas = PhVectorCanvas2d;
using Box = Canvas::Box;

PhGpuTextureFormat formatOf(Canvas::Terms terms) {
  return terms == Canvas::Terms::LinearLight ? PhGpuTextureFormat::RGBA16F
                                             : PhGpuTextureFormat::RGBA8;
}

// The stencil: how often a path goes round a place in the low bits, and
// whether the place is clipped away in the highest.
constexpr uint8_t kClipped = 0x80, kCount = 0x7f;
constexpr int kMostStops = 32;
using Clock = std::chrono::steady_clock;
// Until a shared texture nobody uses is let go of.
constexpr auto kKeptFor = std::chrono::seconds(3);

enum Pipe : uint8_t {
  CountFill,
  CountStroke,
  CoverSolid,
  CoverSolidOdd,
  CoverGradient,
  CoverGradientOdd,
  CoverImage,
  CoverImageOdd,
  Unclip,
  Clip,
  ClipOdd,
  Show,
  ShowScreen,
  ShowExclusion,
  ShowAdd,
  Blend,
  Blur,
  PipeCount
};

enum Program : uint8_t {
  PathOnly,
  QuadOnly,
  Solid,
  GradientOf,
  ImageOf,
  Layer,
  LayerBlend,
  BlurOf,
  ProgramCount
};

struct ProgramSource {
  const char *vertex;
  const char *fragment;
  uint32_t samplers;
  uint32_t uniforms;
};
constexpr std::array<ProgramSource, ProgramCount> kPrograms = {{
    {"vector_path", "vector_none", 0, 0},
    {"vector_quad", "vector_none", 0, 0},
    {"vector_quad", "vector_solid", 0, 1},
    {"vector_quad", "vector_gradient", 0, 1},
    {"vector_quad", "vector_image", 1, 1},
    {"vector_quad", "vector_layer", 2, 1},
    {"vector_quad", "vector_blend", 3, 1},
    {"vector_quad", "vector_blur", 1, 1},
}};

struct PlaceBlock {
  float view[4];
  float rect[4];
};
struct GradientBlock {
  float rowX[4], rowY[4], focal[4];
  int32_t how[4];
  float at[kMostStops];
  float colors[kMostStops][4];
};
struct ImageBlock {
  float rowX[4], rowY[4];
};
struct BlurBlock {
  float place[4], sourceAt[4], along[4];
};
struct LayerBlock {
  float place[4], layerAt[4], maskAt[4], underAt[4];
  int32_t how[4];
  float dark[4], middle[4], bright[4];
};

template <typename Block> PhByteArray bytesOf(const Block &block) {
  return PhByteArray(reinterpret_cast<const uint8_t *>(&block), sizeof(block));
}

struct Pooled {
  std::unique_ptr<PhGpuTexture> texture;
  bool used = false;
  Clock::time_point lastUse;
};
// An image as the GPU has it: premultiplied, and smaller and smaller.
struct Sent {
  std::weak_ptr<const PhImage> image;
  std::unique_ptr<PhGpuTexture> texture; // none if it could not be
};
using SentImages = std::map<const PhImage *, Sent>;

// What passes draw on and nobody reads: the stencil, and with MSAA the colours
// before they are resolved.
struct Attachment {
  std::unique_ptr<PhGpuTexture> texture;
  Clock::time_point lastUse;
};
struct AttachmentKey {
  uint32_t width, height;
  PhGpuTextureFormat format;
  PhGpuSampleCount samples;
  auto operator<=>(const AttachmentKey &) const = default;
};
struct PipelinesKey {
  PhGpuTextureFormat format;
  PhGpuSampleCount samples;
  auto operator<=>(const PipelinesKey &) const = default;
};

// Of each PhBlendMode2d: what covers has all three, and the others the first.
using Pipelines =
    std::array<std::array<std::unique_ptr<PhGpuPipeline>, 3>, PipeCount>;

// Of the whole process. A GPU object holds its device weakly, so these may
// outlive it, and are made anew on the next one.
struct Shared {
  std::mutex mutex;
  std::array<std::unique_ptr<PhGpuShader>, ProgramCount> programs;
  std::map<PipelinesKey, Pipelines> pipelines;
  std::unique_ptr<PhGpuSampler> sampler;
  std::vector<std::unique_ptr<Pooled>> pool;
  std::map<AttachmentKey, Attachment> attachments;
  PhGpuTextureFormat depth = PhGpuTextureFormat::Unknown;
  PhGpuServer *teardownServer = nullptr;

  void drop() {
    for (auto &program : programs)
      program.reset();
    pipelines.clear();
    sampler.reset();
    pool.clear();
    attachments.clear();
    depth = PhGpuTextureFormat::Unknown;
  }
  bool prepare(PhGpuServer &server, const PipelinesKey &key);
  bool makePipeline(PhGpuDevice &device, const PipelinesKey &key, Pipe pipe,
                    PhBlendMode2d blend);
  Pooled *take(PhGpuDevice &device, uint32_t width, uint32_t height,
               PhGpuTextureFormat format);
  PhGpuTexture *attachmentOf(PhGpuDevice &device, const AttachmentKey &key);
  void dropUnused();
  uint64_t bytes() const;
};

Shared &shared() {
  static Shared one;
  return one;
}

PhGpuGraphicsPipelineDesc describe(Pipe pipe, PhGpuTextureFormat depth,
                                   const PipelinesKey &key,
                                   PhBlendMode2d blend) {
  using Op = PhGpuStencilOp;
  using Compare = PhGpuCompareOp;
  PhGpuGraphicsPipelineDesc desc;
  desc.topology = PhGpuPrimitiveTopology::TriangleStrip;
  desc.colorAttachmentFormats = {key.format};
  desc.blendEnable = true;
  desc.dstColorBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
  desc.dstAlphaBlendFactor = PhGpuBlendFactor::OneMinusSrcAlpha;
  if (pipe == Blur) {
    desc.blendEnable = false;
    return desc;
  }
  desc.sampleCount = key.samples;
  desc.depthAttachmentFormat = depth;
  desc.stencilTestEnable = true;
  const auto stencil = [&](Compare compare, uint8_t compareMask, Op pass,
                           Op fail, uint8_t writeMask) {
    desc.stencilFront = {compare, fail, Op::Keep, pass};
    desc.stencilBack = desc.stencilFront;
    desc.stencilCompareMask = compareMask;
    desc.stencilWriteMask = writeMask;
  };
  const auto intoStencil = [&] {
    desc.colorWriteMask = PhGpuColorComponent::None;
    desc.blendEnable = false;
  };
  const auto corners = [&] {
    desc.topology = PhGpuPrimitiveTopology::TriangleList;
    desc.vertexAttributes = {{0, 0, PhGpuVertexFormat::Float2, 0}};
    desc.vertexBindings = {
        {0, sizeof(PhVector2f), PhGpuVertexInputRate::Vertex}};
    intoStencil();
  };
  switch (pipe) {
  case CountFill:
    corners();
    stencil(Compare::Equal, kClipped, Op::IncrementAndWrap, Op::Keep, kCount);
    desc.stencilBack.passOp = Op::DecrementAndWrap;
    break;
  case CountStroke: // once, however many pieces lie there: the reference is 1
    corners();
    stencil(Compare::Equal, kClipped, Op::Replace, Op::Keep, kCount);
    break;
  // What is counted is gone again once it is covered.
  case CoverSolid:
  case CoverGradient:
  case CoverImage:
    stencil(Compare::NotEqual, kCount, Op::Zero, Op::Zero, kCount);
    break;
  case CoverSolidOdd:
  case CoverGradientOdd:
  case CoverImageOdd:
    stencil(Compare::NotEqual, 1, Op::Zero, Op::Zero, kCount);
    break;
  case Unclip:
    intoStencil();
    stencil(Compare::Always, 0xff, Op::Zero, Op::Zero, 0xff);
    break;
  // Where a path has not gone round is clipped away, with kClipped as the
  // reference. A place inside of it was not clipped before: it is 0 again.
  case Clip:
  case ClipOdd:
    intoStencil();
    stencil(Compare::Equal, pipe == Clip ? kCount : 1, Op::Replace, Op::Zero,
            0xff);
    break;
  case Show:
  case ShowScreen:
  case ShowExclusion:
  case ShowAdd:
  case Blend:
    stencil(Compare::Equal, kClipped, Op::Keep, Op::Keep, 0);
    break;
  default:
    break;
  }
  if (pipe == ShowScreen || pipe == ShowExclusion)
    desc.dstColorBlendFactor = PhGpuBlendFactor::OneMinusSrcColor;
  if (pipe == ShowExclusion)
    desc.srcColorBlendFactor = PhGpuBlendFactor::OneMinusDstColor;
  if (pipe == ShowAdd) {
    desc.dstColorBlendFactor = PhGpuBlendFactor::One;
  }
  // An 8-bit alpha ends at 1. A float one would go past it, and take away what
  // the picture is then drawn over.
  if ((pipe == ShowAdd || blend == PhBlendMode2d::Additive) &&
      !phHoldsLinearLight(key.format))
    desc.dstAlphaBlendFactor = PhGpuBlendFactor::One;
  // As PhShapeRenderer2d does them, of a premultiplied colour.
  if (blend == PhBlendMode2d::Additive) {
    desc.dstColorBlendFactor = PhGpuBlendFactor::One;
  } else if (blend == PhBlendMode2d::Multiply) {
    desc.srcColorBlendFactor = PhGpuBlendFactor::DstColor;
    desc.srcAlphaBlendFactor = PhGpuBlendFactor::Zero;
    desc.dstAlphaBlendFactor = PhGpuBlendFactor::One;
  }
  if (pipe == Blend)
    desc.blendEnable = false;
  return desc;
}

Program programOf(Pipe pipe) {
  switch (pipe) {
  case CountFill:
  case CountStroke:
    return PathOnly;
  case CoverSolid:
  case CoverSolidOdd:
    return Solid;
  case CoverGradient:
  case CoverGradientOdd:
    return GradientOf;
  case CoverImage:
  case CoverImageOdd:
    return ImageOf;
  case Show:
  case ShowScreen:
  case ShowExclusion:
  case ShowAdd:
    return Layer;
  case Blend:
    return LayerBlend;
  case Blur:
    return BlurOf;
  default:
    return QuadOnly;
  }
}

bool Shared::prepare(PhGpuServer &server, const PipelinesKey &key) {
  PhGpuDevice &device = *server.device();
  if (teardownServer != &server) {
    teardownServer = &server;
    server.addDeviceTeardownHandler([] {
      Shared &all = shared();
      std::lock_guard lock(all.mutex);
      all.drop();
      all.teardownServer = nullptr;
    });
  }
  if (depth == PhGpuTextureFormat::Unknown)
    depth = device.supportsTextureFormat(PhGpuTextureFormat::D24S8,
                                         PhGpuTextureType::Texture2D,
                                         PhGpuTextureUsage::DepthStencilTarget)
                ? PhGpuTextureFormat::D24S8
                : PhGpuTextureFormat::D32FS8;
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
  for (size_t i = 0; i < ProgramCount; ++i) {
    if (programs[i])
      continue;
    const ProgramSource &source = kPrograms[i];
    auto program = device.newShader();
    if (!program->loadVertexBytecodeFromFile(std::string("exe://shader/") +
                                             source.vertex + ".vert.spv") ||
        !program->loadFragmentBytecodeFromFile(std::string("exe://shader/") +
                                               source.fragment + ".frag.spv")) {
      PH_LOG_ERROR("VectorRenderer: failed to load {}", source.fragment);
      return false;
    }
    program->setVertexUniformBufferCount(1);
    program->setFragmentSamplerCount(source.samplers);
    program->setFragmentUniformBufferCount(source.uniforms);
    if (!program->create() || !program->isValid())
      return false;
    programs[i] = std::move(program);
  }
  for (size_t i = 0; i < PipeCount; ++i)
    if (!makePipeline(device, key, static_cast<Pipe>(i), PhBlendMode2d::Normal))
      return false;
  return true;
}

bool Shared::makePipeline(PhGpuDevice &device, const PipelinesKey &key,
                          Pipe pipe, PhBlendMode2d blend) {
  auto &made = pipelines[key][pipe][static_cast<size_t>(blend)];
  if (made)
    return true;
  PhGpuGraphicsPipelineDesc desc = describe(pipe, depth, key, blend);
  desc.shader = programs[programOf(pipe)].get();
  auto pipeline = device.newPipeline();
  pipeline->setDescriptor(desc);
  if (!pipeline->create()) {
    PH_LOG_ERROR("VectorRenderer: pipeline {} could not be made",
                 static_cast<int>(pipe));
    return false;
  }
  made = std::move(pipeline);
  return true;
}

std::unique_ptr<PhGpuTexture>
send(PhGpuDevice &device, PhGpuCommandBuffer &commands, const PhImage &image) {
  const auto plain = PhImageOps::convert(image, PhPixelFormat::RGBA8);
  if (!plain || !plain->isValid())
    return nullptr;
  uint8_t *p = plain->data();
  for (size_t i = 0, n = plain->totalBytes(); i + 3 < n; i += 4)
    if (const int a = p[i + 3]; a < 255)
      for (size_t k = i; k < i + 3; ++k)
        p[k] = static_cast<uint8_t>((p[k] * a + 127) / 255);
  auto made = device.newTexture();
  made->setFormat(PhGpuTextureFormat::RGBA8);
  made->setSize(static_cast<uint32_t>(plain->width()),
                static_cast<uint32_t>(plain->height()));
  made->setUsage(PhGpuTextureUsage::Sampler | PhGpuTextureUsage::ColorTarget);
  made->setMipLevels(static_cast<uint32_t>(std::bit_width(
      static_cast<uint32_t>(std::max(plain->width(), plain->height())))));
  if (!made->create() || !made->uploadFromImage(commands, *plain))
    return nullptr;
  commands.generateMipmaps(*made);
  return made;
}

std::unique_ptr<PhGpuTexture> newTarget(PhGpuDevice &device, uint32_t width,
                                        uint32_t height,
                                        PhGpuTextureFormat format,
                                        PhGpuTextureUsage usage,
                                        PhGpuSampleCount samples) {
  auto made = device.newTexture();
  made->setFormat(format);
  made->setSize(width, height);
  made->setUsage(usage);
  made->setSampleCount(samples);
  made->setClearColor(PhColor(0.0f, 0.0f, 0.0f, 0.0f));
  if (!made->create())
    return nullptr;
  return made;
}

Pooled *Shared::take(PhGpuDevice &device, uint32_t width, uint32_t height,
                     PhGpuTextureFormat format) {
  Pooled *found = nullptr;
  for (auto &each : pool)
    if (!each->used && each->texture->format() == format &&
        each->texture->width() == width && each->texture->height() == height)
      found = each.get();
  if (!found) {
    auto texture =
        newTarget(device, width, height, format,
                  PhGpuTextureUsage::ColorTarget | PhGpuTextureUsage::Sampler,
                  PhGpuSampleCount::Count1);
    if (!texture)
      return nullptr;
    pool.push_back(std::make_unique<Pooled>());
    found = pool.back().get();
    found->texture = std::move(texture);
  }
  found->used = true;
  found->lastUse = Clock::now();
  return found;
}

PhGpuTexture *Shared::attachmentOf(PhGpuDevice &device,
                                   const AttachmentKey &key) {
  Attachment &made = attachments[key];
  made.lastUse = Clock::now();
  if (!made.texture)
    made.texture =
        newTarget(device, key.width, key.height, key.format,
                  key.format == depth ? PhGpuTextureUsage::DepthStencilTarget
                                      : PhGpuTextureUsage::ColorTarget,
                  key.samples);
  if (!made.texture) {
    attachments.erase(key);
    return nullptr;
  }
  return made.texture.get();
}

void Shared::dropUnused() {
  const auto now = Clock::now();
  const auto old = [&](Clock::time_point lastUse) {
    return now - lastUse > kKeptFor;
  };
  std::erase_if(pool, [&](const auto &each) { return old(each->lastUse); });
  std::erase_if(attachments,
                [&](const auto &each) { return old(each.second.lastUse); });
}

uint64_t Shared::bytes() const {
  const auto of = [](const PhGpuTexture &texture, uint64_t samples) {
    const bool isSmall = texture.format() == PhGpuTextureFormat::RGBA8 ||
                         texture.format() == PhGpuTextureFormat::D24S8;
    return samples * texture.width() * texture.height() * (isSmall ? 4 : 8);
  };
  uint64_t sum = 0;
  for (const auto &each : pool)
    sum += of(*each->texture, 1);
  for (const auto &[key, each] : attachments)
    sum += of(*each.texture, uint64_t{1} << static_cast<int>(key.samples));
  return sum;
}

// The part of the picture a pass draws, and where that is: from the corner of
// a texture of the pool, each of its texels as many pixels as `texel` says.
struct Part {
  Box box;
  std::array<int, 2> texel{1, 1};
  Pooled *on = nullptr;
  size_t lastUser = 0; // a pass; 0: none
};

// One draw, with all that it is made of.
class Drawing {
public:
  Drawing(Shared &all, PhGpuDevice &device, PhGpuCommandBuffer &commands,
          const Canvas &picture, PhGpuBuffer *corners, SentImages &images,
          PhGpuTexture &target, PhGpuSampleCount samples,
          const PhGpuColorTargetInfo *over)
      : _all(all), _device(device), _commands(commands), _picture(picture),
        _corners(corners), _images(images), _target(target), _samples(samples),
        _over(over), _pipes(all.pipelines[{target.format(), samples}]),
        _parts(picture.passCount()) {}
  ~Drawing() {
    for (Part &part : _parts)
      if (part.on)
        part.on->used = false;
  }

  bool run() {
    plan();
    if (!makePipelines())
      return false;
    sendImages();
    const size_t last = _parts.size() - 1;
    for (size_t i = 0; i <= last; ++i) {
      if (i != last && !_parts[i].lastUser)
        continue;
      const Canvas::Pass &pass = _picture.pass(i);
      if (!(pass.blurOf >= 0 ? blur(pass, _parts[i], partOf(pass.blurOf))
                             : fill(pass, _parts[i], i == last)))
        return false;
      for (Part &part : _parts)
        if (part.on && part.lastUser == i) {
          part.on->used = false;
          part.on = nullptr;
        }
    }
    return true;
  }
  uint32_t passes() const { return _passes; }

private:
  struct View {
    int x = 0, y = 0;                  // the target's origin in the picture
    float width = 1.0f, height = 1.0f; // of the whole target, in its pixels
  };

  Box whole() const { return {0, 0, _picture.width(), _picture.height()}; }
  bool isLight() const {
    return _picture.terms() == Canvas::Terms::LinearLight;
  }
  Part &partOf(int pass) { return _parts[static_cast<size_t>(pass)]; }

  // Which passes anybody sees, before any is drawn.
  void plan() {
    const auto uses = [&](int layer, size_t by) {
      if (layer >= 0)
        partOf(layer).lastUser = std::max(partOf(layer).lastUser, by);
    };
    for (size_t i = _parts.size(); i-- > 0;) {
      if (i + 1 < _parts.size() && !_parts[i].lastUser)
        continue;
      const Canvas::Pass &pass = _picture.pass(i);
      uses(pass.blurOf, i);
      for (const Canvas::Op &op : pass.ops) {
        uses(op.layer, i);
        uses(op.show.mask, i);
        uses(op.under, i);
      }
    }
    for (size_t i = 0; i < _parts.size(); ++i)
      _parts[i].box = i + 1 == _parts.size() ? whole() : _picture.pass(i).box;
  }

  static Pipe coverOf(const Canvas::Op &op, bool image) {
    const Pipe plain = image              ? CoverImage
                       : op.gradient >= 0 ? CoverGradient
                                          : CoverSolid;
    return static_cast<Pipe>(plain + (op.evenOdd ? 1 : 0));
  }
  bool isImage(const Canvas::Op &op) const {
    return op.gradient >= 0 &&
           _picture.gradients()[static_cast<size_t>(op.gradient)].paint.image;
  }

  // Those few pictures need, before a pass is begun.
  bool makePipelines() {
    for (size_t i = 0; i < _parts.size(); ++i)
      for (const Canvas::Op &op : _picture.pass(i).ops)
        if (op.blend != PhBlendMode2d::Normal &&
            !_all.makePipeline(_device, {_target.format(), _samples},
                               coverOf(op, isImage(op)), op.blend))
          return false;
    return true;
  }

  void sendImages() {
    std::erase_if(_images,
                  [](const auto &each) { return each.second.image.expired(); });
    for (const Canvas::Gradient &each : _picture.gradients())
      if (const auto &image = each.paint.image;
          image && !_images.contains(image.get()))
        _images[image.get()] = {image, send(_device, _commands, *image)};
  }

  Pooled *takeFor(int width, int height) {
    const int halved = _picture.halvings(width, height);
    const int round = (1 << halved) - 1;
    return _all.take(
        _device, static_cast<uint32_t>((_picture.width() + round) >> halved),
        static_cast<uint32_t>((_picture.height() + round) >> halved),
        _target.format());
  }

  void bind(Pipe pipe, uint8_t reference,
            PhBlendMode2d blend = PhBlendMode2d::Normal) {
    PhGpuPipeline *pipeline = _pipes[pipe][static_cast<size_t>(blend)].get();
    if (_bound != pipeline)
      _commands.bindGraphicsPipeline(*pipeline);
    if (_bound != pipeline || _reference != reference)
      _commands.setStencilReference(reference);
    _bound = pipeline;
    _reference = reference;
  }
  void setView(PlaceBlock &block) const {
    block.view[0] = static_cast<float>(_view.x);
    block.view[1] = static_cast<float>(_view.y);
    block.view[2] = 2.0f / _view.width;
    block.view[3] = -2.0f / _view.height;
  }
  void quad(const Box &box) {
    PlaceBlock block{};
    setView(block);
    block.rect[0] = static_cast<float>(box.x0);
    block.rect[1] = static_cast<float>(box.y0);
    block.rect[2] = static_cast<float>(box.x1);
    block.rect[3] = static_cast<float>(box.y1);
    _commands.pushVertexUniformData(0, bytesOf(block));
    _commands.draw(4);
  }
  void path(const Canvas::Triangles &corners) {
    if (!corners.count || !_corners)
      return;
    // ⚠️ With a pipeline that reads it bound, and again each time: SDL's
    // Direct3D takes the stride from the pipeline of the first draw after this,
    // and one without corners would leave it at 0.
    _commands.bindVertexBuffer(0, *_corners);
    float view[4];
    PlaceBlock block{};
    setView(block);
    std::copy(std::begin(block.view), std::end(block.view), view);
    _commands.pushVertexUniformData(0, bytesOf(view));
    _commands.draw(corners.count, 1, corners.first);
  }
  void scissor(const Box &box) {
    _commands.setScissor(
        {box.x0 - _view.x, box.y0 - _view.y, box.width(), box.height()});
  }

  // As phVectorTexel (vector.hlsli) takes it.
  static void setAt(float (&at)[4], const Part &part) {
    at[0] = static_cast<float>(part.box.x0);
    at[1] = static_cast<float>(part.box.y0);
    at[2] = 1.0f / static_cast<float>(part.on->texture->width() *
                                      static_cast<uint32_t>(part.texel[0]));
    at[3] = 1.0f / static_cast<float>(part.on->texture->height() *
                                      static_cast<uint32_t>(part.texel[1]));
  }

  bool fill(const Canvas::Pass &pass, Part &part, bool last) {
    PhGpuTexture *into = &_target;
    if (!last) {
      part.on = takeFor(part.box.width(), part.box.height());
      if (!part.on)
        return false;
      into = part.on->texture.get();
    }
    const PhGpuColorTargetInfo *over = last ? _over : nullptr;
    const bool resolves = !over && _samples != PhGpuSampleCount::Count1;
    const auto attachment = [&](PhGpuTextureFormat format) {
      return _all.attachmentOf(
          _device, {into->width(), into->height(), format, _samples});
    };
    PhGpuTexture *on = resolves ? attachment(into->format()) : into;
    PhGpuTexture *stencil = attachment(_all.depth);
    if (!on || !stencil)
      return false;
    PhGpuColorTargetInfo color;
    color.texture = on;
    color.resolveTexture = resolves ? into : nullptr;
    color.clearColor = PhColor(0.0f, 0.0f, 0.0f, 0.0f);
    // Whoever still reads the last picture keeps it.
    (resolves ? color.cycleResolveTexture : color.cycle) = last;
    if (over)
      color = *over;
    PhGpuDepthStencilTargetInfo depth;
    depth.texture = stencil;
    depth.clearStencilEnabled = true;
    depth.storeDepth = false;
    if (!_commands.beginRenderPass(&color, 1, &depth))
      return false;
    ++_passes;
    _bound = nullptr;
    _view = {part.box.x0, part.box.y0, static_cast<float>(into->width()),
             static_cast<float>(into->height())};
    int clip = 0;
    for (const Canvas::Op &op : pass.ops) {
      const Box box = op.box.cut(part.box);
      if (box.empty())
        continue;
      if (op.clip != clip) {
        clip = op.clip;
        cutTo(_picture.clips()[static_cast<size_t>(clip)], part.box);
      }
      scissor(box);
      if (op.kind == Canvas::Op::Kind::Show)
        show(op, box);
      else
        cover(op, box);
    }
    _commands.endRenderPass();
    return true;
  }

  void cutTo(const std::vector<Canvas::ClipPath> &paths, const Box &all) {
    scissor(all);
    bind(Unclip, 0);
    quad(all);
    for (const Canvas::ClipPath &each : paths) {
      bind(CountFill, 0);
      path(each.path);
      bind(each.evenOdd ? ClipOdd : Clip, kClipped);
      quad(all);
    }
  }

  void cover(const Canvas::Op &op, const Box &box) {
    const bool strokes = op.kind == Canvas::Op::Kind::Stroke;
    const Canvas::Gradient *gradient =
        op.gradient < 0
            ? nullptr
            : &_picture.gradients()[static_cast<size_t>(op.gradient)];
    PhGpuTexture *image = nullptr;
    if (isImage(op)) {
      image = _images[gradient->paint.image.get()].texture.get();
      if (!image)
        return;
    }
    // A stroke's reference is what it leaves, and says it is not clipped.
    bind(strokes ? CountStroke : CountFill, strokes ? 1 : 0);
    path(op.path);
    bind(coverOf(op, image), 0, op.blend);
    if (image) {
      ImageBlock block{};
      setRows(*gradient, block.rowX, block.rowY);
      block.rowX[3] = isLight() ? 1.0f : 0.0f;
      block.rowY[3] = gradient->paint.opacity;
      _commands.bindFragmentSampler(0, *image, *_all.sampler);
      _commands.pushFragmentUniformData(0, bytesOf(block));
    } else if (gradient) {
      _commands.pushFragmentUniformData(0, bytesOf(gradientBlock(*gradient)));
    } else {
      const float color[4] = {op.color.r, op.color.g, op.color.b, op.color.a};
      _commands.pushFragmentUniformData(0, bytesOf(color));
    }
    quad(box);
  }

  // From the target's pixels to the gradient's places.
  void setRows(const Canvas::Gradient &gradient, float (&toX)[4],
               float (&toY)[4]) const {
    const auto &m = gradient.toGradient;
    const auto x = static_cast<float>(_view.x), y = static_cast<float>(_view.y);
    const float rowX[] = {m[0], m[2], m[0] * x + m[2] * y + m[4]};
    const float rowY[] = {m[1], m[3], m[1] * x + m[3] * y + m[5]};
    std::ranges::copy(rowX, toX);
    std::ranges::copy(rowY, toY);
  }

  GradientBlock gradientBlock(const Canvas::Gradient &gradient) const {
    const Canvas::Paint &paint = gradient.paint;
    GradientBlock block{};
    setRows(gradient, block.rowX, block.rowY);
    // One that is not inside is held to the edge.
    PhVector2f focal = paint.focal;
    if (focal.norm() > 0.99f)
      focal = focal.normalized() * 0.99f;
    block.focal[0] = focal.x();
    block.focal[1] = focal.y();
    block.focal[2] = std::clamp(paint.focalRadius, 0.0f, 0.99f);
    block.focal[3] = paint.opacity;
    block.how[0] = paint.kind == PhVectorPaint::Kind::Radial;
    block.how[1] = static_cast<int32_t>(paint.spread);
    const auto put = [&](int i, float at, const PhColor &color) {
      block.at[i] = at;
      const float rgba[] = {color.r, color.g, color.b, color.a};
      std::ranges::copy(rgba, block.colors[i]);
    };
    const int count = static_cast<int>(
        std::min(paint.stops.size(), static_cast<size_t>(kMostStops) + 1));
    block.how[2] = std::min(count, kMostStops);
    block.how[3] = isLight();
    for (int i = 0; i < block.how[2]; ++i) {
      if (count > kMostStops) { // too many: what they come to, evenly apart
        const float at = static_cast<float>(i) / (kMostStops - 1);
        put(i, at, paint.colorAlong(at));
      } else {
        const auto &stop = paint.stops[static_cast<size_t>(i)];
        put(i, stop.at, stop.color);
      }
    }
    return block;
  }

  void show(const Canvas::Op &op, const Box &box) {
    using How = Canvas::Blend;
    const How blend = op.show.blend;
    const bool reads = op.under >= 0;
    bind(reads                     ? Blend
         : blend == How::Screen    ? ShowScreen
         : blend == How::Exclusion ? ShowExclusion
         : blend == How::Add       ? ShowAdd
                                   : Show,
         0);
    const Part &layer = partOf(op.layer);
    const Part &mask = op.show.mask >= 0 ? partOf(op.show.mask) : layer;
    LayerBlock block{};
    block.place[0] = static_cast<float>(_view.x);
    block.place[1] = static_cast<float>(_view.y);
    block.place[2] = op.show.opacity;
    setAt(block.layerAt, layer);
    block.layerAt[0] += op.show.offset.x();
    block.layerAt[1] += op.show.offset.y();
    setAt(block.maskAt, mask);
    const Canvas::Tones &tones = op.show.tones;
    block.place[3] = std::clamp(tones.amount, 0.0f, 1.0f);
    const auto put = [](const PhColor &c, float (&to)[4]) {
      const float rgba[] = {c.r, c.g, c.b, c.a};
      std::ranges::copy(rgba, to);
    };
    put(tones.dark, block.dark);
    put(tones.middle, block.middle);
    put(tones.bright, block.bright);
    block.how[0] = static_cast<int32_t>(op.show.how);
    block.how[1] = static_cast<int32_t>(blend);
    block.how[2] = isLight();
    _commands.bindFragmentSampler(0, *layer.on->texture, *_all.sampler);
    _commands.bindFragmentSampler(1, *mask.on->texture, *_all.sampler);
    if (reads) {
      setAt(block.underAt, partOf(op.under));
      _commands.bindFragmentSampler(2, *partOf(op.under).on->texture,
                                    *_all.sampler);
    }
    _commands.pushFragmentUniformData(0, bytesOf(block));
    quad(box);
  }

  // Of a wide one the layer is made smaller first: nobody sees it, and it
  // costs no more the wider it is.
  bool blur(const Canvas::Pass &pass, Part &part, const Part &source) {
    float sigma[2] = {pass.sigma.x(), pass.sigma.y()};
    Part from = source;
    bool owned = false;
    const auto step = [&](std::array<int, 2> texel, int axis, float reach) {
      Part to;
      to.box = part.box;
      to.texel = texel;
      const int width = (part.box.width() + texel[0] - 1) / texel[0];
      const int height = (part.box.height() + texel[1] - 1) / texel[1];
      to.on = takeFor(width, height);
      const bool ok = to.on && blurStep(from, to, width, height, axis, reach);
      if (owned)
        from.on->used = false;
      from = to;
      owned = to.on != nullptr;
      return ok;
    };
    std::array<int, 2> texel = {1, 1};
    const Box &box = part.box;
    while (sigma[0] > 4.0f || sigma[1] > 4.0f) {
      if (std::max(box.width() / texel[0], box.height() / texel[1]) <= 8)
        break;
      for (int axis = 0; axis < 2; ++axis)
        if (sigma[axis] > 4.0f) {
          sigma[axis] *= 0.5f;
          texel[static_cast<size_t>(axis)] *= 2;
        }
      if (!step(texel, 0, 0.0f))
        return false;
    }
    for (int axis = 0; axis < 2; ++axis)
      if (sigma[axis] > 0.05f && !step(texel, axis, sigma[axis]))
        return false;
    if (!owned && !step(texel, 0, 0.0f))
      return false;
    part.texel = from.texel;
    part.on = from.on;
    return true;
  }

  bool blurStep(const Part &from, const Part &to, int width, int height,
                int axis, float sigma) {
    PhGpuColorTargetInfo color;
    color.texture = to.on->texture.get();
    color.clearColor = PhColor(0.0f, 0.0f, 0.0f, 0.0f);
    if (!_commands.beginRenderPass(&color, 1))
      return false;
    ++_passes;
    _bound = nullptr;
    bind(Blur, 0);
    _commands.setScissor({0, 0, width, height});
    _view = {0, 0, static_cast<float>(color.texture->width()),
             static_cast<float>(color.texture->height())};
    BlurBlock block{};
    block.place[0] = static_cast<float>(to.box.x0);
    block.place[1] = static_cast<float>(to.box.y0);
    block.place[2] = static_cast<float>(to.texel[0]);
    block.place[3] = static_cast<float>(to.texel[1]);
    setAt(block.sourceAt, from);
    block.along[axis] =
        static_cast<float>(from.texel[static_cast<size_t>(axis)]);
    block.along[2] = sigma;
    block.along[3] = std::min(std::ceil(sigma * 3.0f), 64.0f);
    _commands.bindFragmentSampler(0, *from.on->texture, *_all.sampler);
    _commands.pushFragmentUniformData(0, bytesOf(block));
    quad({0, 0, width, height});
    _commands.endRenderPass();
    return true;
  }

  Shared &_all;
  PhGpuDevice &_device;
  PhGpuCommandBuffer &_commands;
  const Canvas &_picture;
  PhGpuBuffer *_corners;
  SentImages &_images;
  PhGpuTexture &_target;
  PhGpuSampleCount _samples;
  // What the last pass draws on, instead of all of the target.
  const PhGpuColorTargetInfo *_over;
  Pipelines &_pipes;
  std::vector<Part> _parts; // of each pass
  View _view;
  PhGpuPipeline *_bound = nullptr;
  uint8_t _reference = 0;
  uint32_t _passes = 0;
};

} // namespace

struct PhVectorRenderer2d::Impl {
  std::unique_ptr<PhGpuBuffer> corners;
  SentImages images;
  Cost cost;

  bool draw(PhGpuCommandBuffer &commands, const Canvas &picture,
            PhGpuTexture &target, PhGpuSampleCount samples,
            const PhGpuColorTargetInfo *over);

  bool upload(PhGpuDevice &device, const std::vector<PhVector2f> &points) {
    const size_t bytes = points.size() * sizeof(PhVector2f);
    if (bytes == 0)
      return true;
    if (bytes > UINT32_MAX / 2)
      return false;
    if (!corners || !corners->isValid() || corners->size() < bytes) {
      corners = device.newBuffer();
      corners->setType(PhGpuBufferType::Vertex);
      corners->setUsage(PhGpuBufferUsage::Stream);
      corners->setSize(static_cast<uint32_t>(bytes + bytes / 2));
      if (!corners->create()) {
        corners.reset();
        return false;
      }
    }
    return corners->update(
        PhByteArray(reinterpret_cast<const uint8_t *>(points.data()), bytes));
  }
};

PhVectorRenderer2d::PhVectorRenderer2d() : _impl(std::make_unique<Impl>()) {}
PhVectorRenderer2d::~PhVectorRenderer2d() = default;

void PhVectorRenderer2d::release() {
  _impl->corners.reset();
  _impl->images.clear();
}

PhVectorRenderer2d::Cost PhVectorRenderer2d::lastCost() const {
  return _impl->cost;
}

bool PhVectorRenderer2d::draw(PhGpuCommandBuffer &commands,
                              const PhVectorCanvas2d &picture,
                              PhGpuTexture &target, PhGpuSampleCount samples) {
  return _impl->draw(commands, picture, target, samples, nullptr);
}

bool PhVectorRenderer2d::drawOver(PhGpuCommandBuffer &commands,
                                  const PhVectorCanvas2d &picture,
                                  const PhGpuColorTargetInfo &onto) {
  return onto.texture && _impl->draw(commands, picture, *onto.texture,
                                     onto.texture->sampleCount(), &onto);
}

bool PhVectorRenderer2d::Impl::draw(PhGpuCommandBuffer &commands,
                                    const Canvas &picture, PhGpuTexture &target,
                                    PhGpuSampleCount samples,
                                    const PhGpuColorTargetInfo *over) {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  const PhGpuTextureFormat format = formatOf(picture.terms());
  if (!server || !server->device() || !target.isValid() ||
      target.format() != format || picture.width() <= 0 ||
      picture.height() <= 0 ||
      target.width() != static_cast<uint32_t>(picture.width()) ||
      target.height() != static_cast<uint32_t>(picture.height()))
    return false;
  PhGpuDevice &device = *server->device();
  while (!over && samples != PhGpuSampleCount::Count1 &&
         !device.supportsSampleCount(format, samples))
    samples = static_cast<PhGpuSampleCount>(static_cast<uint8_t>(samples) - 1);

  Shared &all = shared();
  std::lock_guard lock(all.mutex);
  if (!all.prepare(*server, {format, samples}) ||
      !upload(device, picture.corners()))
    return false;
  bool drawn = false;
  {
    Drawing drawing(all, device, commands, picture,
                    picture.corners().empty() ? nullptr : corners.get(), images,
                    target, samples, over);
    drawn = drawing.run();
    cost.passes = drawing.passes();
  }
  all.dropUnused();
  cost.sharedBytes = all.bytes();
  return drawn;
}

std::shared_ptr<PhImage>
PhVectorRenderer2d::image(const PhVectorCanvas2d &picture) {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device() || picture.width() <= 0 ||
      picture.height() <= 0 || picture.terms() != Canvas::Terms::Signal)
    return nullptr;
  auto target = server->device()->newTexture();
  target->setFormat(PhGpuTextureFormat::RGBA8);
  target->setSize(static_cast<uint32_t>(picture.width()),
                  static_cast<uint32_t>(picture.height()));
  target->setUsage(PhGpuTextureUsage::ColorTarget | PhGpuTextureUsage::Sampler);
  auto image = std::make_shared<PhImage>(picture.width(), picture.height(),
                                         PhPixelFormat::RGBA8);
  auto commands = server->device()->acquireCommandBuffer();
  if (!target->create() || !commands || !commands->isValid() ||
      !draw(*commands, picture, *target) ||
      !target->download(*commands, image->data()))
    return nullptr;
  PhImageOps::unpremultiply(*image);
  return image;
}
