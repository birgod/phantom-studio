#include "cv/PhMatting.hpp"

#include "core/PhFrameStamp.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "core/PhTensor.hpp"
#include "ml/PhMlBackend.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <optional>

namespace {

constexpr int kRecurrentStates = 4;
// RVM is given the picture itself (it looks at a share of it, and brings its
// edges back up to it); past this it is given less.
constexpr int kLargestRecurrentPicture = 1920;
constexpr int kRecurrentResolution = 288;
constexpr int kResolution = 512;
constexpr int kMultiple = 32;

const PhTensorSpec *findSpec(const std::vector<PhTensorSpec> &specs,
                             const std::string &name) {
  for (const auto &spec : specs)
    if (spec.name == name)
      return &spec;
  return nullptr;
}

std::string stateName(int k, char way) { return std::format("r{}{}", k, way); }

std::shared_ptr<const PhImage> asRgb(const PhImage &picture) {
  if (picture.format() == PhPixelFormat::RGB8)
    return std::shared_ptr<const PhImage>(std::shared_ptr<const PhImage>(),
                                          &picture);
  return PhImageOps::convert(picture, PhPixelFormat::RGB8);
}

// The source pixels an output pixel reads along one axis, and how much of
// each: averaged over its footprint when shrinking, between the two nearest
// when growing.
struct Taps {
  std::vector<int> first, count;
  std::vector<int> index;
  std::vector<float> weight;

  Taps(int from, int to) {
    first.resize(to);
    count.resize(to);
    const double step = static_cast<double>(from) / to;
    for (int o = 0; o < to; ++o) {
      first[o] = static_cast<int>(index.size());
      if (step > 1.0) {
        // ⚠️ Each source pixel by how much of it the footprint covers: with
        // whole pixels only, a 3.5 times shrink averaged 3 here and 4 there,
        // and a small thing's score moved by a tenth against OpenCV's
        // INTER_AREA.
        const double begin = o * step, end = (o + 1) * step;
        const int a =
            std::clamp(static_cast<int>(std::floor(begin)), 0, from - 1);
        const int b = std::clamp(static_cast<int>(std::ceil(end)), a + 1, from);
        for (int i = a; i < b; ++i) {
          const double covered =
              std::min<double>(i + 1, end) - std::max<double>(i, begin);
          if (covered <= 1e-9)
            continue;
          index.push_back(i);
          weight.push_back(static_cast<float>(covered / step));
        }
      } else {
        const double x = std::clamp((o + 0.5) * step - 0.5, 0.0,
                                    static_cast<double>(from - 1));
        const int x0 = static_cast<int>(x);
        const int x1 = std::min(x0 + 1, from - 1);
        const float f = static_cast<float>(x - x0);
        index.push_back(x0);
        weight.push_back(1.0f - f);
        if (x1 != x0) {
          index.push_back(x1);
          weight.push_back(f);
        }
      }
      count[o] = static_cast<int>(index.size()) - first[o];
    }
  }
};

// The alpha tensor's grid: [1, 1, h, w], [1, h, w, 1] or [1, h, w].
bool alphaGrid(const PhTensor &alpha, int &h, int &w) {
  const auto &shape = alpha.shape();
  if (shape.size() == 4 && shape[1] == 1) {
    h = static_cast<int>(shape[2]);
    w = static_cast<int>(shape[3]);
  } else if (shape.size() == 4 && shape[3] == 1) {
    h = static_cast<int>(shape[1]);
    w = static_cast<int>(shape[2]);
  } else if (shape.size() == 3) {
    h = static_cast<int>(shape[1]);
    w = static_cast<int>(shape[2]);
  } else {
    return false;
  }
  return h > 0 && w > 0 && alpha.floatData() &&
         alpha.elementCount() == static_cast<int64_t>(h) * w;
}

// cv::blur with a replicated border: the mean of size x size about each value,
// for `channels` interleaved channels.
void boxBlur(std::vector<float> &values, int width, int height, int channels,
             int size) {
  if (size <= 1)
    return;
  const int before = size / 2, after = size - 1 - before;
  const float scale = 1.0f / static_cast<float>(size);
  std::vector<float> line, sums(channels);
  const auto pass = [&](int length, int lines, int stride, int lineStride) {
    line.resize(static_cast<size_t>(length) * channels);
    for (int l = 0; l < lines; ++l) {
      float *base = values.data() + static_cast<size_t>(l) * lineStride;
      for (int i = 0; i < length; ++i)
        for (int c = 0; c < channels; ++c)
          line[static_cast<size_t>(i) * channels + c] =
              base[static_cast<size_t>(i) * stride + c];
      const auto at = [&](int i, int c) {
        return line[static_cast<size_t>(std::clamp(i, 0, length - 1)) *
                        channels +
                    c];
      };
      for (int c = 0; c < channels; ++c) {
        float sum = 0.0f;
        for (int i = -before; i <= after; ++i)
          sum += at(i, c);
        sums[c] = sum;
      }
      for (int i = 0; i < length; ++i) {
        for (int c = 0; c < channels; ++c) {
          base[static_cast<size_t>(i) * stride + c] = sums[c] * scale;
          sums[c] += at(i + after + 1, c) - at(i - before, c);
        }
      }
    }
  };
  pass(width, height, channels, width * channels);
  pass(height, width, width * channels, channels);
}

} // namespace

std::string PhMattingModel::describe() const {
  if (!valid())
    return error;
  if (recurrent)
    return "Robust Video Matting";
  if (width > 0 && height > 0)
    return std::format("a {}x{} matting model", width, height);
  return "a matting model of any size";
}

PhMattingModel phMattingModelOf(const std::vector<PhTensorSpec> &inputs,
                                const std::vector<PhTensorSpec> &outputs) {
  PhMattingModel model;
  const auto halfPrecision = [&](const PhTensorSpec &spec) {
    if (spec.dtype == PhTensorDType::Float32)
      return false;
    model.error = std::format("The model takes {} pictures: use its fp32 file.",
                              phDTypeName(spec.dtype));
    return true;
  };

  // RVM: the picture, its memory of the frames before, and the share of the
  // picture it sees.
  if (const PhTensorSpec *src = findSpec(inputs, "src");
      src && findSpec(inputs, "r1i") && findSpec(inputs, "downsample_ratio")) {
    model.recurrent = true;
    model.picture = "src";
    model.values = PhMattingValues::Unit;
    if (halfPrecision(*src))
      return model;
    for (int k = 1; k <= kRecurrentStates; ++k)
      if (!findSpec(inputs, stateName(k, 'i')) ||
          !findSpec(outputs, stateName(k, 'o'))) {
        model.error = std::format("The recurrent model has no {} / {}.",
                                  stateName(k, 'i'), stateName(k, 'o'));
        return model;
      }
    if (!findSpec(outputs, "pha")) {
      model.error = "The recurrent model gives no alpha (pha).";
      return model;
    }
    model.alpha = "pha";
    if (findSpec(outputs, "fgr"))
      model.foreground = "fgr";
    return model;
  }

  if (inputs.size() != 1) {
    model.error = std::format(
        "The model takes {} inputs: a matting model takes a picture.",
        inputs.size());
    return model;
  }
  const PhTensorSpec &input = inputs.front();
  const auto &shape = input.shape;
  if (shape.size() != 4 || (shape[1] != 3 && shape[3] != 3)) {
    model.error = "The model's input is not a picture ([1, 3, H, W] or "
                  "[1, H, W, 3]).";
    return model;
  }
  if (halfPrecision(input))
    return model;
  model.picture = input.name;
  model.nhwc = shape[1] != 3;
  const int64_t h = model.nhwc ? shape[1] : shape[2];
  const int64_t w = model.nhwc ? shape[2] : shape[3];
  if (h > 0 && w > 0) {
    model.width = static_cast<int>(w);
    model.height = static_cast<int>(h);
  }
  // BiRefNet's exports name the picture so; a large fixed square is its kind
  // too. A model of any size is MODNet's kind, a small one MediaPipe's.
  if (input.name == "input_image" ||
      (model.width > 0 && std::min(model.width, model.height) >= 512))
    model.values = PhMattingValues::ImageNet;
  else if (model.width == 0)
    model.values = PhMattingValues::Centered;
  else
    model.values = PhMattingValues::Unit;

  const PhTensorSpec *alpha = findSpec(outputs, "pha");
  if (!alpha && !outputs.empty())
    alpha = &outputs.front();
  if (!alpha) {
    model.error = "The model gives nothing.";
    return model;
  }
  const auto &out = alpha->shape;
  const bool oneChannel =
      out.size() == 3 ||
      (out.size() == 4 && (out[1] == 1 || out[3] == 1 || out[1] < 0));
  if (!oneChannel) {
    model.error = "The model's output is not one alpha ([1, 1, H, W]): it may "
                  "tell several kinds of thing apart rather than matte.";
    return model;
  }
  model.alpha = alpha->name;
  return model;
}

PhMattingInputSize phMattingInputSize(const PhMattingModel &model,
                                      const PhMattingSettings &settings,
                                      int pictureWidth, int pictureHeight) {
  PhMattingInputSize size;
  if (pictureWidth <= 0 || pictureHeight <= 0)
    return size;
  if (model.recurrent) {
    const double scale =
        std::min(1.0, static_cast<double>(kLargestRecurrentPicture) /
                          std::max(pictureWidth, pictureHeight));
    size.width =
        std::max(1, static_cast<int>(std::lround(pictureWidth * scale)));
    size.height =
        std::max(1, static_cast<int>(std::lround(pictureHeight * scale)));
    const int resolution =
        settings.resolution > 0 ? settings.resolution : kRecurrentResolution;
    size.downsample = std::clamp(static_cast<float>(resolution) /
                                     std::min(size.width, size.height),
                                 0.05f, 1.0f);
    return size;
  }
  if (model.width > 0 && model.height > 0) {
    size.width = model.width;
    size.height = model.height;
    return size;
  }
  const int resolution =
      settings.resolution > 0 ? settings.resolution : kResolution;
  const double scale =
      static_cast<double>(resolution) / std::min(pictureWidth, pictureHeight);
  const auto round = [&](int side) {
    return std::max(kMultiple,
                    static_cast<int>(std::lround(side * scale / kMultiple)) *
                        kMultiple);
  };
  size.width = round(pictureWidth);
  size.height = round(pictureHeight);
  return size;
}

std::shared_ptr<PhTensor> phMattingInput(const PhImage &picture, int width,
                                         int height, bool nhwc,
                                         PhMattingValues values) {
  if (width <= 0 || height <= 0 || !picture.isValid())
    return nullptr;
  const auto rgb = asRgb(picture);
  if (!rgb)
    return nullptr;
  const int sw = rgb->width(), sh = rgb->height();
  std::array<float, 3> mean{0.0f, 0.0f, 0.0f}, deviation{1.0f, 1.0f, 1.0f};
  if (values == PhMattingValues::Centered) {
    mean = {0.5f, 0.5f, 0.5f};
    deviation = {0.5f, 0.5f, 0.5f};
  } else if (values == PhMattingValues::ImageNet) {
    mean = {0.485f, 0.456f, 0.406f};
    deviation = {0.229f, 0.224f, 0.225f};
  }
  std::array<float, 3> scale, offset;
  for (int c = 0; c < 3; ++c) {
    scale[c] = 1.0f / (255.0f * deviation[c]);
    offset[c] = -mean[c] / deviation[c];
  }

  auto tensor = std::make_shared<PhTensor>(
      nhwc ? std::vector<int64_t>{1, height, width, 3}
           : std::vector<int64_t>{1, 3, height, width});
  tensor->setLayout(nhwc ? PhTensorLayout::NHWC : PhTensorLayout::NCHW);
  float *out = tensor->floatData();
  const uint8_t *src = rgb->data();
  const size_t plane = static_cast<size_t>(width) * height;
  const auto put = [&](int x, int y, const float *v) {
    const size_t at = static_cast<size_t>(y) * width + x;
    for (int c = 0; c < 3; ++c) {
      const float value = v[c] * scale[c] + offset[c];
      if (nhwc)
        out[at * 3 + c] = value;
      else
        out[c * plane + at] = value;
    }
  };

  if (sw == width && sh == height) {
    for (int y = 0; y < height; ++y)
      for (int x = 0; x < width; ++x) {
        const uint8_t *p = src + (static_cast<size_t>(y) * sw + x) * 3;
        const float v[3] = {static_cast<float>(p[0]), static_cast<float>(p[1]),
                            static_cast<float>(p[2])};
        put(x, y, v);
      }
    return tensor;
  }

  const Taps across(sw, width), down(sh, height);
  std::vector<float> row(static_cast<size_t>(sw) * 3);
  for (int y = 0; y < height; ++y) {
    // This output row, read across the source's full width first.
    std::fill(row.begin(), row.end(), 0.0f);
    for (int t = down.first[y]; t < down.first[y] + down.count[y]; ++t) {
      const uint8_t *line = src + static_cast<size_t>(down.index[t]) * sw * 3;
      const float w = down.weight[t];
      for (size_t i = 0; i < row.size(); ++i)
        row[i] += w * static_cast<float>(line[i]);
    }
    for (int x = 0; x < width; ++x) {
      float v[3] = {0.0f, 0.0f, 0.0f};
      for (int t = across.first[x]; t < across.first[x] + across.count[x];
           ++t) {
        const float *p = row.data() + static_cast<size_t>(across.index[t]) * 3;
        const float w = across.weight[t];
        v[0] += w * p[0];
        v[1] += w * p[1];
        v[2] += w * p[2];
      }
      put(x, y, v);
    }
  }
  return tensor;
}

std::shared_ptr<PhImage> phMatteFromTensor(const PhTensor &alpha, int width,
                                           int height, bool logits,
                                           float clipBlack, float clipWhite) {
  int h = 0, w = 0;
  if (width <= 0 || height <= 0 || !alphaGrid(alpha, h, w))
    return nullptr;
  std::vector<float> grid(alpha.floatData(),
                          alpha.floatData() + static_cast<size_t>(h) * w);
  if (logits)
    for (float &v : grid)
      v = 1.0f / (1.0f + std::exp(-v));

  const float black = std::clamp(clipBlack, 0.0f, 1.0f);
  const float white = std::clamp(clipWhite, 0.0f, 1.0f);
  const auto clip = [&](float a) {
    if (white <= black)
      return a > black ? 1.0f : 0.0f;
    return std::clamp((a - black) / (white - black), 0.0f, 1.0f);
  };

  auto image = std::make_shared<PhImage>(width, height, PhPixelFormat::R8);
  uint8_t *out = image->data();
  // Between the four nearest, the grid's pixels centred on the picture's.
  const float sx = static_cast<float>(w) / width;
  const float sy = static_cast<float>(h) / height;
  std::vector<int> x0(width), x1(width);
  std::vector<float> fx(width);
  for (int x = 0; x < width; ++x) {
    const float u =
        std::clamp((x + 0.5f) * sx - 0.5f, 0.0f, static_cast<float>(w - 1));
    x0[x] = static_cast<int>(u);
    x1[x] = std::min(x0[x] + 1, w - 1);
    fx[x] = u - static_cast<float>(x0[x]);
  }
  for (int y = 0; y < height; ++y) {
    const float v =
        std::clamp((y + 0.5f) * sy - 0.5f, 0.0f, static_cast<float>(h - 1));
    const int y0 = static_cast<int>(v);
    const int y1 = std::min(y0 + 1, h - 1);
    const float fy = v - static_cast<float>(y0);
    const float *r0 = grid.data() + static_cast<size_t>(y0) * w;
    const float *r1 = grid.data() + static_cast<size_t>(y1) * w;
    uint8_t *line = out + static_cast<size_t>(y) * width;
    for (int x = 0; x < width; ++x) {
      const float top = r0[x0[x]] + fx[x] * (r0[x1[x]] - r0[x0[x]]);
      const float bottom = r1[x0[x]] + fx[x] * (r1[x1[x]] - r1[x0[x]]);
      line[x] = static_cast<uint8_t>(
          std::lround(clip(top + fy * (bottom - top)) * 255.0f));
    }
  }
  return image;
}

std::shared_ptr<PhImage> phEstimateForeground(const PhImage &picture,
                                              const PhImage &alpha) {
  const auto rgb = asRgb(picture);
  if (!rgb || alpha.format() != PhPixelFormat::R8 ||
      alpha.width() != rgb->width() || alpha.height() != rgb->height())
    return nullptr;
  const int w = rgb->width(), h = rgb->height();
  const size_t n = static_cast<size_t>(w) * h;
  std::vector<float> image(n * 3), a(n);
  for (size_t i = 0; i < n * 3; ++i)
    image[i] = rgb->data()[i] * (1.0f / 255.0f);
  for (size_t i = 0; i < n; ++i)
    a[i] = alpha.data()[i] * (1.0f / 255.0f);

  // The blurs' sizes are those BiRefNet uses on its 1024-pixel pictures,
  // scaled to this one.
  const float scale = static_cast<float>(std::min(w, h)) / 1024.0f;
  const int wide = std::max(3, static_cast<int>(std::lround(90.0f * scale)));
  const int near = std::max(3, static_cast<int>(std::lround(6.0f * scale)));

  // One estimate: the foreground blurred where it is foreground, the
  // background where it is background, and the picture explained by the two.
  std::vector<float> blurredAlpha, fa, b1a;
  const auto estimate = [&](const std::vector<float> &f,
                            const std::vector<float> &b, int size,
                            std::vector<float> &foreground,
                            std::vector<float> &background) {
    blurredAlpha = a;
    boxBlur(blurredAlpha, w, h, 1, size);
    fa.resize(n * 3);
    b1a.resize(n * 3);
    for (size_t i = 0; i < n; ++i)
      for (int c = 0; c < 3; ++c) {
        fa[i * 3 + c] = f[i * 3 + c] * a[i];
        b1a[i * 3 + c] = b[i * 3 + c] * (1.0f - a[i]);
      }
    boxBlur(fa, w, h, 3, size);
    boxBlur(b1a, w, h, 3, size);
    foreground.resize(n * 3);
    background.resize(n * 3);
    for (size_t i = 0; i < n; ++i) {
      const float ba = blurredAlpha[i];
      for (int c = 0; c < 3; ++c) {
        const size_t k = i * 3 + c;
        const float bf = fa[k] / (ba + 1e-5f);
        const float bb = b1a[k] / ((1.0f - ba) + 1e-5f);
        background[k] = bb;
        foreground[k] =
            std::clamp(bf + a[i] * (image[k] - a[i] * bf - (1.0f - a[i]) * bb),
                       0.0f, 1.0f);
      }
    }
  };
  std::vector<float> f1, b1, f2, b2;
  estimate(image, image, wide, f1, b1);
  estimate(f1, b1, near, f2, b2);

  auto out = std::make_shared<PhImage>(w, h, PhPixelFormat::RGB8);
  for (size_t i = 0; i < n * 3; ++i)
    out->data()[i] = static_cast<uint8_t>(std::lround(f2[i] * 255.0f));
  return out;
}

std::shared_ptr<PhImage> phCutout(const PhImage &picture,
                                  const PhMatte &matte) {
  if (!matte.alpha || matte.alpha->width() != picture.width() ||
      matte.alpha->height() != picture.height())
    return nullptr;
  std::shared_ptr<const PhImage> colour = matte.foreground;
  if (!colour || colour->width() != picture.width() ||
      colour->height() != picture.height())
    colour = asRgb(picture);
  if (!colour)
    return nullptr;
  const int w = picture.width(), h = picture.height();
  auto out = std::make_shared<PhImage>(w, h, PhPixelFormat::RGBA8);
  const uint8_t *rgb = colour->data();
  const uint8_t *a = matte.alpha->data();
  uint8_t *dst = out->data();
  const size_t n = static_cast<size_t>(w) * h;
  for (size_t i = 0; i < n; ++i) {
    dst[i * 4 + 0] = rgb[i * 3 + 0];
    dst[i * 4 + 1] = rgb[i * 3 + 1];
    dst[i * 4 + 2] = rgb[i * 3 + 2];
    dst[i * 4 + 3] = a[i];
  }
  return out;
}

struct PhMatting::Impl {
  std::unique_ptr<PhMlSession> session;
  PhMattingModel model;
  // RVM's memory, and the input it was made for.
  std::array<std::shared_ptr<PhTensor>, kRecurrentStates> states;
  int stateWidth = 0, stateHeight = 0;
  float stateDownsample = 0.0f;
  // Whether the model gives logits rather than alpha: read off its first
  // answer (the background of any picture is far below 0).
  std::optional<bool> logits;
  float milliseconds = 0.0f;
};

PhMatting::PhMatting(std::unique_ptr<PhMlSession> session)
    : _impl(std::make_unique<Impl>()) {
  _impl->session = std::move(session);
  if (_impl->session)
    _impl->model = phMattingModelOf(_impl->session->inputSpecs(),
                                    _impl->session->outputSpecs());
  else
    _impl->model.error = "The model does not load.";
}

PhMatting::~PhMatting() = default;

const PhMattingModel &PhMatting::model() const { return _impl->model; }

float PhMatting::modelMilliseconds() const { return _impl->milliseconds; }

void PhMatting::reset() {
  for (auto &state : _impl->states)
    state.reset();
  _impl->stateWidth = _impl->stateHeight = 0;
}

bool PhMatting::run(const PhImage &picture, const PhMattingSettings &settings,
                    PhMatte &matte, std::string &error) {
  matte = {};
  const PhMattingModel &model = _impl->model;
  if (!model.valid()) {
    error = model.error;
    return false;
  }
  if (!picture.isValid() || picture.width() <= 0 || picture.height() <= 0) {
    error = "No picture.";
    return false;
  }
  const PhMattingValues values =
      settings.values == PhMattingValues::Auto ? model.values : settings.values;
  const PhMattingInputSize size =
      phMattingInputSize(model, settings, picture.width(), picture.height());
  auto input =
      phMattingInput(picture, size.width, size.height, model.nhwc, values);
  if (!input) {
    error = "The picture cannot be read.";
    return false;
  }
  PhTensorMap inputs{{model.picture, input}};
  if (model.recurrent) {
    if (size.width != _impl->stateWidth || size.height != _impl->stateHeight ||
        size.downsample != _impl->stateDownsample) {
      reset();
      _impl->stateWidth = size.width;
      _impl->stateHeight = size.height;
      _impl->stateDownsample = size.downsample;
    }
    for (int k = 0; k < kRecurrentStates; ++k)
      inputs[stateName(k + 1, 'i')] =
          _impl->states[k] ? _impl->states[k] : PhTensor::zeros({1, 1, 1, 1});
    const float downsample = size.downsample;
    inputs["downsample_ratio"] = PhTensor::fromFloats({1}, &downsample);
  }

  const int64_t start = PhFrameStamp::now();
  PhTensorMap outputs = _impl->session->run(inputs);
  _impl->milliseconds = static_cast<float>(PhFrameStamp::now() - start) * 1e-6f;
  const auto found = outputs.find(model.alpha);
  if (found == outputs.end() || !found->second) {
    // A memory the model refused is not one to keep.
    reset();
    error = "The model did not run.";
    return false;
  }
  if (model.recurrent)
    for (int k = 0; k < kRecurrentStates; ++k) {
      const auto state = outputs.find(stateName(k + 1, 'o'));
      _impl->states[k] = state != outputs.end() ? state->second : nullptr;
    }

  const PhTensor &alpha = *found->second;
  if (!_impl->logits && alpha.floatData()) {
    const float *v = alpha.floatData();
    const auto [low, high] = std::minmax_element(v, v + alpha.elementCount());
    if (low != v + alpha.elementCount())
      _impl->logits = *low < -0.05f || *high > 1.05f;
  }
  matte.alpha = phMatteFromTensor(alpha, picture.width(), picture.height(),
                                  _impl->logits.value_or(false),
                                  settings.clipBlack, settings.clipWhite);
  if (!matte.alpha) {
    error = "The model's alpha is not a picture.";
    return false;
  }

  if (!model.foreground.empty()) {
    const auto fgr = outputs.find(model.foreground);
    const PhTensor *colour = fgr != outputs.end() ? fgr->second.get() : nullptr;
    if (colour && colour->floatData() && colour->rank() == 4 &&
        colour->dim(1) == 3) {
      const int h = static_cast<int>(colour->dim(2));
      const int w = static_cast<int>(colour->dim(3));
      auto image = std::make_shared<PhImage>(w, h, PhPixelFormat::RGB8);
      const float *src = colour->floatData();
      const size_t plane = static_cast<size_t>(w) * h;
      for (size_t i = 0; i < plane; ++i)
        for (int c = 0; c < 3; ++c)
          image->data()[i * 3 + c] = static_cast<uint8_t>(
              std::lround(std::clamp(src[c * plane + i], 0.0f, 1.0f) * 255.0f));
      matte.foreground =
          w == picture.width() && h == picture.height()
              ? image
              : PhImageOps::resize(*image, picture.width(), picture.height());
    }
  } else if (settings.decontaminate) {
    matte.foreground = phEstimateForeground(picture, *matte.alpha);
  }
  return true;
}

PH_REGISTRATION {
  PhEnum<PhMattingValues>("MattingValues")
      .module("CV")
      .value("Auto", PhMattingValues::Auto)
      .value("Unit", PhMattingValues::Unit)
      .value("Centered", PhMattingValues::Centered)
      .value("ImageNet", PhMattingValues::ImageNet);
}
