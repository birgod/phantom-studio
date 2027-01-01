#include "render/PhVectorRenderer2d.hpp"

#include "PhEngine.hpp"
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
#include "gpu/PhGpuUploads.hpp"
#include "render/PhGradientBlock2d.hpp"
#include "render/PhTargetTerms.hpp"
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

PhGpuTextureFormat stencilFormatOf(const PhGpuDevice &device) {
  return device.supportsTextureFormat(PhGpuTextureFormat::D24S8,
                                      PhGpuTextureType::Texture2D,
                                      PhGpuTextureUsage::DepthStencilTarget)
             ? PhGpuTextureFormat::D24S8
             : PhGpuTextureFormat::D32FS8;
}

bool canHold(PhGpuTextureFormat format, Canvas::Terms terms) {
  return terms == Canvas::Terms::LinearLight
             ? format == PhGpuTextureFormat::RGBA16F
             : format == PhGpuTextureFormat::RGBA8 ||
                   format == PhGpuTextureFormat::RGBA16;
}

// What a layer is put out of focus on, step by step. In 8 bits each step would
// round, and the wider a blur the more of them there are: some renderers round
// down, and it came out darker.
constexpr PhGpuTextureFormat kBlurFormat = PhGpuTextureFormat::RGBA16F;

// The stencil: how often a path goes round a place in the low bits, and
// whether the place is clipped away in the highest.
constexpr uint8_t kClipped = 0x80, kCount = 0x7f;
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

template <typename Block> std::span<const uint8_t> bytesOf(const Block &block) {
  return {reinterpret_cast<const uint8_t *>(&block), sizeof(block)};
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

constexpr PipelinesKey kBlurKey{kBlurFormat, PhGpuSampleCount::Count1};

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
  // Of a device that may be another one: what goes by that, and with it.
  void meet(PhGpuServer &server);
  bool prepare(PhGpuServer &server, const PipelinesKey &key);
  bool makePipeline(PhGpuDevice &device, const PipelinesKey &key, Pipe pipe,
                    PhBlendMode2d blend);
  Pooled *take(PhGpuDevice &device, uint32_t width, uint32_t height,
               PhGpuTextureFormat format);
  PhGpuTexture *attachmentOf(PhGpuDevice &device, const AttachmentKey &key);
  PhGpuTexture *stencilOf(PhGpuDevice &device, const PhGpuTexture &beside,
                          PhGpuSampleCount samples) {
    return attachmentOf(device,
                        {beside.width(), beside.height(), depth, samples});
  }
  void dropUnused();
  uint64_t bytes() const;
};

Shared &shared() {
  static Shared one;
  return one;
}

// Whether a gradient is not multiplied by how opaque it is before the blend,
// which rounds to 8 bits what it is given (vector_gradient.frag.hlsl).
bool takesStraight(PhGpuTextureFormat format, PhBlendMode2d blend) {
  return !phHoldsLinearLight(format) && blend != PhBlendMode2d::Multiply;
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
  if (takesStraight(key.format, blend) &&
      (pipe == CoverGradient || pipe == CoverGradientOdd))
    desc.srcColorBlendFactor = PhGpuBlendFactor::SrcAlpha;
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

void Shared::meet(PhGpuServer &server) {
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
    depth = stencilFormatOf(*server.device());
}

bool Shared::prepare(PhGpuServer &server, const PipelinesKey &key) {
  PhGpuDevice &device = *server.device();
  meet(server);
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
    if (i != Blur &&
        !makePipeline(device, key, static_cast<Pipe>(i), PhBlendMode2d::Normal))
      return false;
  return makePipeline(device, kBlurKey, Blur, PhBlendMode2d::Normal);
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
    const uint32_t texel = texture.format() == PhGpuTextureFormat::D32FS8
                               ? 8
                               : phTexelBytes(texture.format());
    return samples * texture.width() * texture.height() * texel;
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

// One draw, with all that it is made of. Its corners come after `before` others
// in the buffer.
class Drawing {
public:
  Drawing(Shared &all, PhGpuDevice &device, PhGpuCommandBuffer &commands,
          const Canvas &picture, PhGpuBuffer *corners, uint32_t before,
          SentImages &images, PhGpuTexture &target, PhGpuSampleCount samples,
          const Box &shown)
      : _all(all), _device(device), _commands(commands), _picture(picture),
        _corners(corners), _before(before), _images(images), _target(target),
        _samples(samples), _shown(shown),
        _pipes(all.pipelines[{target.format(), samples}]),
        _blurPipes(all.pipelines[kBlurKey]), _parts(picture.passCount()) {}
  Drawing(const Drawing &) = delete;
  Drawing &operator=(const Drawing &) = delete;
  ~Drawing() {
    for (Part &part : _parts)
      if (part.on)
        part.on->used = false;
  }

  // All but the last pass.
  bool begin() {
    plan();
    if (!makePipelines())
      return false;
    sendImages();
    for (size_t i = 0; i + 1 < _parts.size(); ++i) {
      if (!_parts[i].lastUser)
        continue;
      const Canvas::Pass &pass = _picture.pass(i);
      if (!(pass.blurOf >= 0 ? blur(pass, _parts[i], partOf(pass.blurOf))
                             : fill(pass, _parts[i])))
        return false;
      for (Part &part : _parts)
        if (part.on && part.lastUser == i) {
          part.on->used = false;
          part.on = nullptr;
        }
    }
    return true;
  }
  // The last one, in a pass of its own that clears the target.
  bool end() { return fill(_picture.pass(_parts.size() - 1), _parts.back()); }
  // Or in the pass that is open on the target with a stencil of nothing, which
  // it leaves like that.
  void endHere() {
    cover(_picture.pass(_parts.size() - 1), _parts.back(), _target);
  }
  uint32_t passes() const { return _passes; }

private:
  struct View {
    int x = 0, y = 0;                  // the target's origin in the picture
    float width = 1.0f, height = 1.0f; // of the whole target, in its pixels
  };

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
      _parts[i].box = i + 1 == _parts.size() ? _shown : _picture.pass(i).box;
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

  Pooled *takeFor(int width, int height, PhGpuTextureFormat format) {
    const int halved = _picture.halvings(width, height);
    const int round = (1 << halved) - 1;
    return _all.take(
        _device, static_cast<uint32_t>((_picture.width() + round) >> halved),
        static_cast<uint32_t>((_picture.height() + round) >> halved), format);
  }

  void bind(Pipe pipe, uint8_t reference,
            PhBlendMode2d blend = PhBlendMode2d::Normal) {
    const Pipelines &pipes = pipe == Blur ? _blurPipes : _pipes;
    PhGpuPipeline *pipeline = pipes[pipe][static_cast<size_t>(blend)].get();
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
    _commands.draw(corners.count, 1, _before + corners.first);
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

  bool fill(const Canvas::Pass &pass, Part &part) {
    const bool last = &part == &_parts.back();
    PhGpuTexture *into = &_target;
    if (!last) {
      part.on = takeFor(part.box.width(), part.box.height(), _target.format());
      if (!part.on)
        return false;
      into = part.on->texture.get();
    }
    const bool resolves = _samples != PhGpuSampleCount::Count1;
    PhGpuTexture *on =
        resolves ? _all.attachmentOf(_device, {into->width(), into->height(),
                                               into->format(), _samples})
                 : into;
    PhGpuTexture *stencil = _all.stencilOf(_device, *into, _samples);
    if (!on || !stencil)
      return false;
    PhGpuColorTargetInfo color;
    color.texture = on;
    color.resolveTexture = resolves ? into : nullptr;
    color.clearColor = PhColor(0.0f, 0.0f, 0.0f, 0.0f);
    // Whoever still reads the last picture keeps it.
    (resolves ? color.cycleResolveTexture : color.cycle) = last;
    const PhGpuDepthStencilTargetInfo depth =
        PhVectorRenderer2d::stencilTarget(stencil);
    if (!_commands.beginRenderPass(&color, 1, &depth))
      return false;
    ++_passes;
    cover(pass, part, *into);
    _commands.endRenderPass();
    return true;
  }

  // What the open pass is on, `into`, is of `part`.
  void cover(const Canvas::Pass &pass, const Part &part,
             const PhGpuTexture &into) {
    _bound = nullptr;
    _view = {part.box.x0, part.box.y0, static_cast<float>(into.width()),
             static_cast<float>(into.height())};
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
    if (clip != 0)
      cutTo({}, part.box);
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
      _commands.pushFragmentUniformData(
          0, bytesOf(gradientBlock(*gradient, op.blend)));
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

  PhGradientBlock2d gradientBlock(const Canvas::Gradient &gradient,
                                  PhBlendMode2d blend) const {
    const Canvas::Paint &paint = gradient.paint;
    PhGradientBlock2d block;
    block.setPaint(paint);
    setRows(gradient, block.rowX, block.rowY);
    block.focal[3] = paint.opacity;
    const PhGpuTextureFormat format = _target.format();
    block.how[3] = (isLight() ? 1 : 0) |
                   (takesStraight(format, blend) ? 2 : 0) |
                   (phIsFinerThan8Bits(format) ? 0 : 4);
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
    block.how[2] = phTargetTerms(_target.format());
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
      to.on = takeFor(width, height, kBlurFormat);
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
  uint32_t _before;
  SentImages &_images;
  PhGpuTexture &_target;
  PhGpuSampleCount _samples;
  Box _shown; // what of the picture the target is of
  Pipelines &_pipes;
  Pipelines &_blurPipes;
  std::vector<Part> _parts; // of each pass
  View _view;
  PhGpuPipeline *_bound = nullptr;
  uint8_t _reference = 0;
  uint32_t _passes = 0;
};

} // namespace

struct PhVectorRenderer2d::Impl {
  std::unique_ptr<PhGpuBuffer> corners;
  std::unique_ptr<PhGpuUploads> uploads;
  std::vector<PhVector2f> together; // of several pictures
  SentImages images;
  Cost cost;
  std::vector<std::unique_ptr<Drawing>> begun;
  size_t next = 0; // of them

  // False where none of `pictures` can be drawn on `target`.
  bool begin(PhGpuCommandBuffer &commands, Pictures pictures,
             PhGpuTexture &target, PhGpuSampleCount samples, const Box *part);
  void end();
  bool upload(PhGpuDevice &device, PhGpuCommandBuffer &commands,
              std::span<const PhVector2f> points);
};

// With the shared ones locked.
bool PhVectorRenderer2d::Impl::upload(PhGpuDevice &device,
                                      PhGpuCommandBuffer &commands,
                                      std::span<const PhVector2f> points) {
  if (points.empty())
    return true;
  const size_t bytes = points.size_bytes();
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
  if (!uploads)
    uploads = device.newUploads();
  return uploads->add(
             *corners,
             {reinterpret_cast<const uint8_t *>(points.data()), bytes}) &&
         uploads->send(commands);
}

bool PhVectorRenderer2d::Impl::begin(PhGpuCommandBuffer &commands,
                                     Pictures pictures, PhGpuTexture &target,
                                     PhGpuSampleCount samples,
                                     const Box *part) {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device() || !target.isValid() || pictures.empty() ||
      !begun.empty())
    return false;
  const Canvas &first = *pictures.front();
  const Box shown = part ? *part : Box{0, 0, first.width(), first.height()};
  const PhGpuTextureFormat format = target.format();
  if (!canHold(format, first.terms()) || first.width() <= 0 ||
      first.height() <= 0 || shown.empty() ||
      target.width() != static_cast<uint32_t>(shown.width()) ||
      target.height() != static_cast<uint32_t>(shown.height()) ||
      std::ranges::any_of(pictures, [&](const Canvas *picture) {
        return picture->width() != first.width() ||
               picture->height() != first.height() ||
               picture->terms() != first.terms();
      }))
    return false;
  PhGpuDevice &device = *server->device();
  std::span<const PhVector2f> points = first.corners();
  if (pictures.size() > 1) {
    together.clear();
    for (const Canvas *picture : pictures)
      together.insert(together.end(), picture->corners().begin(),
                      picture->corners().end());
    points = together;
  }

  Shared &all = shared();
  std::lock_guard lock(all.mutex);
  if (!all.prepare(*server, {format, samples}) ||
      !upload(device, commands, points))
    return false;
  cost.passes = 0;
  uint32_t before = 0;
  bool isReady = true;
  for (const Canvas *picture : pictures) {
    begun.push_back(std::make_unique<Drawing>(
        all, device, commands, *picture,
        picture->corners().empty() ? nullptr : corners.get(), before, images,
        target, samples, shown));
    before += static_cast<uint32_t>(picture->corners().size());
    isReady = isReady && begun.back()->begin();
  }
  next = 0;
  if (!isReady)
    begun.clear();
  return isReady;
}

void PhVectorRenderer2d::Impl::end() {
  Shared &all = shared();
  std::lock_guard lock(all.mutex);
  for (const auto &drawing : begun)
    cost.passes += drawing->passes();
  begun.clear();
  all.dropUnused();
  cost.sharedBytes = all.bytes();
}

PhVectorRenderer2d::PhVectorRenderer2d() : _impl(std::make_unique<Impl>()) {}
PhVectorRenderer2d::~PhVectorRenderer2d() = default;

void PhVectorRenderer2d::release() {
  _impl->corners.reset();
  _impl->uploads.reset();
  _impl->images.clear();
}

PhVectorRenderer2d::Cost PhVectorRenderer2d::lastCost() const {
  return _impl->cost;
}

PhGpuTextureFormat PhVectorRenderer2d::stencilFormat() {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  return server && server->device() ? stencilFormatOf(*server->device())
                                    : PhGpuTextureFormat::Unknown;
}

bool PhVectorRenderer2d::draw(PhGpuCommandBuffer &commands,
                              const PhVectorCanvas2d &picture,
                              PhGpuTexture &target, PhGpuSampleCount samples) {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  while (server && server->device() && samples != PhGpuSampleCount::Count1 &&
         !server->device()->supportsSampleCount(target.format(), samples))
    samples = static_cast<PhGpuSampleCount>(static_cast<uint8_t>(samples) - 1);
  const Canvas *const one[] = {&picture};
  if (!_impl->begin(commands, one, target, samples, nullptr))
    return false;
  bool isDrawn = false;
  {
    std::lock_guard lock(shared().mutex);
    isDrawn = _impl->begun.front()->end();
  }
  _impl->end();
  return isDrawn;
}

PhGpuTexture *PhVectorRenderer2d::begin(PhGpuCommandBuffer &commands,
                                        Pictures pictures, PhGpuTexture &onto,
                                        const Box *part) {
  const PhGpuSampleCount samples = onto.sampleCount();
  if (!_impl->begin(commands, pictures, onto, samples, part))
    return nullptr;
  PhGpuTexture *stencil = nullptr;
  {
    Shared &all = shared();
    std::lock_guard lock(all.mutex);
    if (PhGpuDevice *device =
            PhEngine::instance().getSubsystem<PhGpuServer>().device())
      stencil = all.stencilOf(*device, onto, samples);
  }
  if (!stencil)
    _impl->end();
  return stencil;
}

void PhVectorRenderer2d::drawNext(PhGpuCommandBuffer &commands) {
  if (_impl->next >= _impl->begun.size())
    return;
  std::lock_guard lock(shared().mutex);
  _impl->begun[_impl->next++]->endHere();
}

void PhVectorRenderer2d::end() { _impl->end(); }

bool PhVectorRenderer2d::drawOver(PhGpuCommandBuffer &commands,
                                  const PhVectorCanvas2d &picture,
                                  const PhGpuColorTargetInfo &onto,
                                  const Box *part) {
  const Canvas *const one[] = {&picture};
  PhGpuDepthStencilTargetInfo stencil = stencilTarget(
      onto.texture ? begin(commands, one, *onto.texture, part) : nullptr);
  if (!stencil.texture)
    return false;
  const bool isOpen = commands.beginRenderPass(&onto, 1, &stencil);
  if (isOpen) {
    ++_impl->cost.passes;
    drawNext(commands);
    commands.endRenderPass();
  }
  end();
  return isOpen;
}

PhGpuTexture *PhVectorRenderer2d::stencilFor(const PhGpuTexture &onto) {
  auto *server = PhEngine::instance().findSubsystem<PhGpuServer>();
  if (!server || !server->device() || !onto.isValid())
    return nullptr;
  Shared &all = shared();
  std::lock_guard lock(all.mutex);
  all.meet(*server);
  PhGpuTexture *stencil =
      all.stencilOf(*server->device(), onto, onto.sampleCount());
  all.dropUnused();
  return stencil;
}

PhGpuDepthStencilTargetInfo
PhVectorRenderer2d::stencilTarget(PhGpuTexture *stencil) {
  PhGpuDepthStencilTargetInfo target;
  target.texture = stencil;
  target.clearStencilEnabled = true;
  target.storeDepth = false;
  return target;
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
