#include "graph/nodes/signal/PhSignalImageNodes.hpp"

#include "audio/dsp/PhAudioLending.hpp"
#include "audio/dsp/PhAudioMath.hpp"
#include "audio/dsp/PhAudioTable.hpp"
#include "core/PhImage.hpp"
#include "core/PhImageOps.hpp"
#include "graph/PhGraphMeta.hpp"
#include "graph/PhGraphPort.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <utility>
#include <vector>

namespace {

// ── A picture as sound ─────────────────────────────────────────────────────

using Color = std::array<float, 3>;

// Pixels that can be read as they are, whoever made them.
struct Picture {
  std::shared_ptr<const PhImage> image;
  const uint8_t *data = nullptr;
  int width = 0;
  int height = 0;
  PhPixelFormat format = PhPixelFormat::Unknown;

  static bool reads(PhPixelFormat format) {
    switch (format) {
    case PhPixelFormat::R8:
    case PhPixelFormat::RG8:
    case PhPixelFormat::RGB8:
    case PhPixelFormat::RGBA8:
    case PhPixelFormat::BGR8:
    case PhPixelFormat::BGRA8:
    case PhPixelFormat::R32F:
    case PhPixelFormat::RG32F:
    case PhPixelFormat::RGBA32F:
      return true;
    default:
      return false;
    }
  }

  bool isFloat() const { return phIsFloatFormat(format); }

  Color at(int x, int y) const {
    const size_t pixel = static_cast<size_t>(y) * static_cast<size_t>(width) +
                         static_cast<size_t>(x);
    const auto byte = [&](size_t size, size_t channel) {
      return static_cast<float>(data[pixel * size + channel]) / 255.0f;
    };
    const auto real = [&](size_t size, size_t channel) {
      float value = 0.0f;
      std::memcpy(&value, data + (pixel * size + channel) * sizeof(float),
                  sizeof(float));
      return std::isfinite(value) ? value : 0.0f;
    };
    switch (format) {
    case PhPixelFormat::R8: {
      const float grey = byte(1, 0);
      return {grey, grey, grey};
    }
    case PhPixelFormat::RG8:
      return {byte(2, 0), byte(2, 1), 0.0f};
    case PhPixelFormat::RGB8:
      return {byte(3, 0), byte(3, 1), byte(3, 2)};
    case PhPixelFormat::RGBA8:
      return {byte(4, 0), byte(4, 1), byte(4, 2)};
    case PhPixelFormat::BGR8:
      return {byte(3, 2), byte(3, 1), byte(3, 0)};
    case PhPixelFormat::BGRA8:
      return {byte(4, 2), byte(4, 1), byte(4, 0)};
    case PhPixelFormat::R32F: {
      const float grey = real(1, 0);
      return {grey, grey, grey};
    }
    case PhPixelFormat::RG32F:
      return {real(2, 0), real(2, 1), 0.0f};
    case PhPixelFormat::RGBA32F:
      return {real(4, 0), real(4, 1), real(4, 2)};
    default:
      return {};
    }
  }

  // As a Table is read: with `wrap` a pixel is where it begins, and without it
  // 1 is the last.
  Color read(double x, double y, bool wrap, bool smooth) const {
    if (!std::isfinite(x) || !std::isfinite(y))
      return {};
    x = wrap ? x - std::floor(x) : std::clamp(x, 0.0, 1.0);
    y = std::clamp(y, 0.0, 1.0);
    if (!smooth)
      return at(std::min(static_cast<int>(x * width), width - 1),
                std::min(static_cast<int>(y * height), height - 1));
    x *= wrap ? width : width - 1;
    y *= height - 1;
    const int left = std::min(static_cast<int>(x), width - 1);
    const int top = std::min(static_cast<int>(y), height - 1);
    const int right = left + 1 < width ? left + 1 : wrap ? 0 : left;
    const int below = std::min(top + 1, height - 1);
    const auto across = static_cast<float>(x - left);
    const auto down = static_cast<float>(y - top);
    const Color a = at(left, top);
    const Color b = at(right, top);
    const Color c = at(left, below);
    const Color d = at(right, below);
    Color color{};
    for (size_t i = 0; i < color.size(); ++i) {
      const float upper = a[i] + (b[i] - a[i]) * across;
      const float lower = c[i] + (d[i] - c[i]) * across;
      color[i] = upper + (lower - upper) * down;
    }
    return color;
  }
};

using Pictures = PhAudioLending<Picture>;

constexpr int kOutputs = 4; // brightness, red, green, blue
// How long the step from one picture to the next takes to be gone, in seconds:
// sixty clicks a second would be a buzz.
constexpr double kSettling = 0.004;

class PictureProcessor : public PhAudioProcessor {
private:
  std::shared_ptr<const Pictures> _pictures;
  uint64_t _number = 0; // of the picture that is being read
  // Of every channel that goes out: what it was last, and by how much that is
  // off from what the picture says.
  std::vector<float> _last;
  std::vector<float> _off;
  float _stays = 0.0f;
  PhAudioGlide _x;
  PhAudioGlide _y;

public:
  explicit PictureProcessor(std::shared_ptr<const Pictures> pictures)
      : _pictures(std::move(pictures)) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    const auto channels =
        static_cast<size_t>(std::max(setup.outputChannels, 0));
    _last.assign(channels, 0.0f);
    _off.assign(channels, 0.0f);
    _stays = static_cast<float>(1.0 - phApproach(kSettling, setup.sampleRate));
    _x.prepare(0.005, setup.sampleRate);
    _y.prepare(0.005, setup.sampleRate);
  }
  void takeOver(PhAudioProcessor &previous) override {
    auto *from = dynamic_cast<PictureProcessor *>(&previous);
    if (!from || from->_last.size() != _last.size())
      return;
    _number = from->_number;
    _last.swap(from->_last);
    _off.swap(from->_off);
    _x.takeOver(from->_x);
    _y.takeOver(from->_y);
  }

  void process(const PhAudioProcessBlock &block) override {
    const auto loan = _pictures->borrow();
    const Picture *picture = loan.get();
    const bool isAnother = loan.number() != _number;
    _number = loan.number();
    _x.setTarget(phParameter(block, 0));
    _y.setTarget(phParameter(block, 1));
    const bool wrap = phParameter(block, 2) != 0.0f;
    const bool smooth = phParameter(block, 3) != 0.0f;
    const bool bipolar =
        phParameter(block, 4) != 0.0f && picture && !picture->isFloat();
    const PhAudioPort xPin = block.inputPort(0);
    const PhAudioPort yPin = block.inputPort(1);
    const int channels = block.outputPort(0).channels;

    for (int f = 0; f < block.frames; ++f) {
      const double atX = _x.next();
      const double atY = _y.next();
      for (int c = 0; c < channels; ++c) {
        const float *x = phPinChannel(block, xPin, c);
        const float *y = phPinChannel(block, yPin, c);
        std::array<float, kOutputs> out{};
        if (picture) {
          const Color color = picture->read(
              atX + (x ? x[f] : 0.0f), atY + (y ? y[f] : 0.0f), wrap, smooth);
          out = {0.2126f * color[0] + 0.7152f * color[1] + 0.0722f * color[2],
                 color[0], color[1], color[2]};
          if (bipolar)
            for (float &one : out)
              one = one * 2.0f - 1.0f;
        }
        for (int pin = 0; pin < kOutputs; ++pin) {
          const PhAudioPort port = block.outputPort(pin);
          if (c >= port.channels)
            continue;
          const auto to = static_cast<size_t>(port.first + c);
          float value = out[static_cast<size_t>(pin)];
          if (to < _last.size()) {
            if (isAnother && f == 0)
              _off[to] = _last[to] - value;
            value += _off[to];
            _off[to] *= _stays;
            if (std::abs(_off[to]) < 1e-7f)
              _off[to] = 0.0f;
            _last[to] = value;
          }
          block.output[port.first + c][f] = value;
        }
      }
    }
  }
};

// ── Sound as a picture ─────────────────────────────────────────────────────

// Points further apart than this have no line between them; and no more of it
// is drawn in a frame of the sound.
constexpr int kLongestLine = 256;

// What is drawn on: three numbers a pixel, of which a grey one has the first.
// The audio thread draws, and the graph looks and lets it fade.
struct Canvas {
  const int width;
  const int height;
  std::vector<std::atomic<float>> cells;
  std::atomic<bool> isColored{false};
  std::atomic<int> row{0};          // where the pen is
  std::atomic<bool> goesDown{true}; // by itself
  std::atomic<uint64_t> frames{0};  // of sound that was drawn

  Canvas(int width, int height)
      : width(width), height(height),
        cells(static_cast<size_t>(width) * static_cast<size_t>(height) * 3) {}

  size_t cellOf(int x, int y) const {
    return (static_cast<size_t>(y) * static_cast<size_t>(width) +
            static_cast<size_t>(x)) *
           3;
  }
  float at(size_t cell) const {
    return cells[cell].load(std::memory_order_relaxed);
  }
  void clear() {
    for (std::atomic<float> &cell : cells)
      cell.store(0.0f, std::memory_order_relaxed);
  }
  // What is drawn meanwhile stays as it is drawn.
  void fade(float stays) {
    for (std::atomic<float> &cell : cells) {
      float value = cell.load(std::memory_order_relaxed);
      if (value != 0.0f)
        cell.compare_exchange_strong(
            value, std::abs(value) < 1e-3f ? 0.0f : value * stays,
            std::memory_order_relaxed);
    }
  }
};

class DrawingProcessor : public PhAudioProcessor {
private:
  std::shared_ptr<Canvas> _canvas;
  int _sampleRate = 48000;

  struct Point {
    int x = 0;
    int y = 0;
    Color color{};
  };
  Point _last;
  bool _isDown = false; // whether there is a last one to go on from
  double _across = 0.0; // in pixels, by itself
  int _row = 0;
  float _lastX = std::numeric_limits<float>::quiet_NaN(); // none yet

  void nextRow() {
    _row = (_row + 1) % _canvas->height;
    _isDown = false;
  }

  void dot(int x, int y, const Color &color, bool isColored) {
    const size_t cell = _canvas->cellOf(x, y);
    for (size_t i = 0; i < (isColored ? color.size() : 1); ++i)
      _canvas->cells[cell + i].store(color[i], std::memory_order_relaxed);
  }

  // From the last point, which is there already, to this one.
  void draw(const Point &to, bool fill, bool isColored) {
    const int dx = to.x - _last.x;
    const int dy = to.y - _last.y;
    const int length = std::max(std::abs(dx), std::abs(dy));
    if (fill && _isDown && length > 1 && length <= kLongestLine)
      for (int i = 1; i < length; ++i) {
        const float along = static_cast<float>(i) / static_cast<float>(length);
        Color color;
        for (size_t c = 0; c < color.size(); ++c)
          color[c] = _last.color[c] + (to.color[c] - _last.color[c]) * along;
        dot(_last.x + static_cast<int>(std::lround(dx * along)),
            _last.y + static_cast<int>(std::lround(dy * along)), color,
            isColored);
      }
    dot(to.x, to.y, to.color, isColored);
    _last = to;
    _isDown = true;
  }

public:
  explicit DrawingProcessor(std::shared_ptr<Canvas> canvas)
      : _canvas(std::move(canvas)) {}

  void prepare(const PhAudioProcessSetup &setup) override {
    _sampleRate = std::max(setup.sampleRate, 1);
  }
  void takeOver(PhAudioProcessor &previous) override {
    const auto *from = dynamic_cast<DrawingProcessor *>(&previous);
    if (!from || from->_canvas != _canvas)
      return;
    _last = from->_last;
    _isDown = from->_isDown;
    _across = from->_across;
    _row = from->_row;
    _lastX = from->_lastX;
  }

  void process(const PhAudioProcessBlock &block) override {
    const PhAudioPort in = block.inputPort(0);
    const PhAudioPort xPin = block.inputPort(1);
    const PhAudioPort yPin = block.inputPort(2);
    if (!in.connected && !xPin.connected && !yPin.connected)
      return;
    const float *x = xPin.connected ? phPinChannel(block, xPin, 0) : nullptr;
    const float *y = yPin.connected ? phPinChannel(block, yPin, 0) : nullptr;
    const float *values[3] = {};
    for (int c = 0; c < 3 && in.connected; ++c)
      values[c] = c < in.channels ? block.input[in.first + c] : nullptr;
    const bool isColored = in.connected && in.channels >= 3;
    const int width = _canvas->width;
    const int height = _canvas->height;
    const double frames =
        static_cast<double>(phParameter(block, 0)) * _sampleRate;
    const double step = frames > 0.0 ? width / std::max(frames, 1.0) : 1.0;
    const bool fill = phParameter(block, 2) != 0.0f;
    const bool precise = phParameter(block, 3) != 0.0f;
    const bool bipolar = phParameter(block, 1) != 0.0f && !precise;
    const auto level = [&](float value) {
      value = PhAudioTable::held(value);
      return bipolar ? value * 0.5f + 0.5f : value;
    };
    const auto pixel = [](float place, int count) {
      return std::min(static_cast<int>(std::clamp(place, 0.0f, 1.0f) *
                                       static_cast<float>(count)),
                      count - 1);
    };

    for (int f = 0; f < block.frames; ++f) {
      if ((x && !std::isfinite(x[f])) || (y && !std::isfinite(y[f]))) {
        _isDown = false;
        continue;
      }
      Point point;
      if (x) {
        // Back at the beginning, or the end: it has been across.
        if (!y && std::abs(x[f] - _lastX) > 0.5f)
          nextRow();
        _lastX = x[f];
        point.x = pixel(x[f], width);
      } else {
        point.x = std::min(static_cast<int>(_across), width - 1);
      }
      point.y = y ? pixel(y[f], height) : _row;
      if (!in.connected)
        point.color.fill(1.0f);
      else if (isColored)
        point.color = {level(values[0][f]), level(values[1][f]),
                       level(values[2][f])};
      else
        point.color.fill(level(values[1] ? (values[0][f] + values[1][f]) * 0.5f
                               : values[0] ? values[0][f]
                                           : 0.0f));
      draw(point, fill, isColored);
      if (x)
        continue;
      _across += step;
      if (_across >= width - 1e-6) {
        _across = std::fmod(_across, static_cast<double>(width));
        if (_across > width - 1e-6)
          _across = 0.0;
        if (y)
          _isDown = false;
        else
          nextRow();
      }
    }
    _canvas->isColored.store(isColored, std::memory_order_relaxed);
    _canvas->goesDown.store(y == nullptr, std::memory_order_relaxed);
    _canvas->row.store(_row, std::memory_order_relaxed);
    _canvas->frames.fetch_add(static_cast<uint64_t>(block.frames),
                              std::memory_order_release);
  }
};

} // namespace

struct PhSignalImageNode::Impl {
  explicit Impl(PhSignalImageNode *node) : status(node) {}

  std::shared_ptr<Pictures> pictures = std::make_shared<Pictures>();
  std::shared_ptr<const PhImage> last;
  PhStatus status;

  // What is read of `image`; null, and why in the status, when it cannot be.
  std::shared_ptr<const Picture>
  pictureOf(std::shared_ptr<const PhImage> image) {
    if (!image || !image->isValid() || image->width() < 1 ||
        image->height() < 1) {
      status.info("Waiting for a picture.");
      return nullptr;
    }
    // A picture that is packed for the GPU.
    if (PhImageOps::needsExpansion(image->format()))
      image = PhImageOps::convert(*image, PhPixelFormat::RGBA8);
    if (!image || !Picture::reads(image->format())) {
      status.error("Pictures of this format cannot be read. Put an Image "
                   "Convert before it");
      return nullptr;
    }
    status.ok("Ready");
    auto picture = std::make_shared<Picture>();
    picture->data = image->data();
    picture->width = image->width();
    picture->height = image->height();
    picture->format = image->format();
    picture->image = std::move(image);
    return picture;
  }
};

PhSignalImageNode::PhSignalImageNode()
    : PhSignalSettingsNode("Image Signal", {0.0f, 0.0f, 1.0f, 1.0f, 1.0f}),
      _impl(std::make_unique<Impl>(this)) {
  // Every frame: one that found no room is put in with the next.
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("image", "image");
  addSignalInput("x");
  addSignalInput("y");
  addSignalOutput("brightness");
  addSignalOutput("red");
  addSignalOutput("green");
  addSignalOutput("blue");
}

PhSignalImageNode::~PhSignalImageNode() = default;

PhDiagnostic PhSignalImageNode::status() const { return _impl->status.get(); }

void PhSignalImageNode::process() {
  std::shared_ptr<const PhImage> image =
      findInput("image")->value().getAs<PhImage>();
  if (image && image == _impl->last)
    return;
  auto picture = _impl->pictureOf(image);
  if (!picture && !_impl->last)
    return;
  if (_impl->pictures->put(std::move(picture)))
    _impl->last = std::move(image);
}

void PhSignalImageNode::onStop() {
  _impl->pictures->put(nullptr);
  _impl->last.reset();
  PhSignalSettingsNode::onStop();
}

int PhSignalImageNode::outputPortChannels(int, std::span<const int> inputs,
                                          int) const {
  return inputs.empty() ? 1 : std::max(1, std::ranges::max(inputs));
}

std::unique_ptr<PhAudioProcessor>
PhSignalImageNode::createProcessor(const PhAudioProcessSetup &) const {
  return std::make_unique<PictureProcessor>(_impl->pictures);
}

struct PhSignalToImageNode::Impl {
  int width = 256;
  int height = 256;
  float fade = 0.0f;
  bool scroll = false;
  std::shared_ptr<Canvas> canvas = std::make_shared<Canvas>(width, height);
  uint64_t generation = 0; // of the canvas
  uint64_t seenClear = 0;
  uint64_t frames = 0; // of the canvas, that the graph has seen
  std::atomic<int> sampleRate{48000};

  void renew() {
    canvas = std::make_shared<Canvas>(width, height);
    frames = 0;
    ++generation;
  }

  std::shared_ptr<PhImage> picture(bool precise) const {
    const bool isColored = canvas->isColored.load(std::memory_order_relaxed);
    const PhPixelFormat format = !precise    ? PhPixelFormat::RGBA8
                                 : isColored ? PhPixelFormat::RGBA32F
                                             : PhPixelFormat::R32F;
    auto image = std::make_shared<PhImage>(width, height, format);
    uint8_t *to = image->data();
    const bool rolls =
        scroll && canvas->goesDown.load(std::memory_order_relaxed);
    const int first =
        rolls ? canvas->row.load(std::memory_order_relaxed) + 1 : 0;
    for (int y = 0; y < height; ++y) {
      size_t cell = canvas->cellOf(0, (first + y) % height);
      for (int x = 0; x < width; ++x, cell += 3) {
        const float grey = canvas->at(cell);
        const float color[4] = {grey, isColored ? canvas->at(cell + 1) : grey,
                                isColored ? canvas->at(cell + 2) : grey, 1.0f};
        if (precise) {
          const size_t bytes = (isColored ? 4 : 1) * sizeof(float);
          std::memcpy(to, color, bytes);
          to += bytes;
          continue;
        }
        for (const float one : color)
          *to++ =
              static_cast<uint8_t>(std::clamp(one, 0.0f, 1.0f) * 255.0f + 0.5f);
      }
    }
    return image;
  }
};

PhSignalToImageNode::PhSignalToImageNode()
    : PhSignalSettingsNode("Signal to Image", {0.0f, 1.0f, 1.0f, 0.0f}),
      _impl(std::make_unique<Impl>()) {
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addExecInput("clear");
  addSignalInput("in");
  addSignalInput("x");
  addSignalInput("y");
  addOutput("image", "image");
}

PhSignalToImageNode::~PhSignalToImageNode() = default;

int PhSignalToImageNode::imageWidth() const { return _impl->width; }
void PhSignalToImageNode::setImageWidth(int width) {
  width = std::clamp(width, 1, kLargest);
  if (_impl->width == width)
    return;
  _impl->width = width;
  _impl->renew();
  notifyPropertyChanged("imageWidth");
}

int PhSignalToImageNode::imageHeight() const { return _impl->height; }
void PhSignalToImageNode::setImageHeight(int height) {
  height = std::clamp(height, 1, kLargest);
  if (_impl->height == height)
    return;
  _impl->height = height;
  _impl->renew();
  notifyPropertyChanged("imageHeight");
}

void PhSignalToImageNode::setPrecise(bool precise) {
  if (precise == this->precise())
    return;
  _impl->renew(); // what is there was drawn for the other
  setSetting(3, precise ? 1.0f : 0.0f, 0.0f, 1.0f, "precise");
}

float PhSignalToImageNode::fade() const { return _impl->fade; }
void PhSignalToImageNode::setFade(float seconds) {
  if (!std::isfinite(seconds))
    return;
  seconds = std::clamp(seconds, 0.0f, 3600.0f);
  if (_impl->fade == seconds)
    return;
  _impl->fade = seconds;
  notifyPropertyChanged("fade");
}

bool PhSignalToImageNode::scroll() const { return _impl->scroll; }
void PhSignalToImageNode::setScroll(bool scroll) {
  if (_impl->scroll == scroll)
    return;
  _impl->scroll = scroll;
  notifyPropertyChanged("scroll");
}

void PhSignalToImageNode::onStart() {
  PhSignalSettingsNode::onStart();
  _impl->seenClear = findInput("clear")->revision();
  _impl->canvas->clear();
  _impl->frames = _impl->canvas->frames.load();
}

void PhSignalToImageNode::process() {
  Impl &impl = *_impl;
  const uint64_t clear = findInput("clear")->revision();
  const bool clears = std::exchange(impl.seenClear, clear) != clear;
  if (clears)
    impl.canvas->clear();
  const uint64_t frames = impl.canvas->frames.load(std::memory_order_acquire);
  const uint64_t drawn = frames - std::exchange(impl.frames, frames);
  if (drawn == 0 && !clears && findOutput("image")->value().isValid())
    return;
  if (drawn > 0 && impl.fade > 0.0f)
    impl.canvas->fade(static_cast<float>(
        std::exp(-static_cast<double>(drawn) /
                 (static_cast<double>(impl.fade) * impl.sampleRate.load()))));
  findOutput("image")->setValue(PhVariant(impl.picture(precise())));
}

std::unique_ptr<PhAudioProcessor>
PhSignalToImageNode::createProcessor(const PhAudioProcessSetup &setup) const {
  _impl->sampleRate.store(std::max(setup.sampleRate, 1));
  return std::make_unique<DrawingProcessor>(_impl->canvas);
}

uint64_t PhSignalToImageNode::processorSignature() const {
  return _impl->generation;
}

PH_REGISTRATION {
  using Reads = PhSignalImageNode;
  PhType<Reads>("SignalImageNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Label, "Image Signal")
      .typeMeta(PhMeta::Description,
                "A picture or a video read as a sound: x and y say where, from "
                "0 to 1 across it and down it. Under a Phasor at x each row is "
                "a waveform, and y goes from one to the next.")
      .property("x", &Reads::x, &Reads::setX)
      .meta(PhMeta::Description,
            "Where across it, from the left. What is wired to x is added.")
      .meta(PhMeta::Min, -1.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .property("y", &Reads::y, &Reads::setY)
      .meta(PhMeta::Description,
            "Where down it, from the top. What is wired to y is added.")
      .meta(PhMeta::Min, -1.0)
      .meta(PhMeta::Max, 1.0)
      .meta(PhMeta::Step, 0.01)
      .property("wrap", &Reads::wrap, &Reads::setWrap)
      .meta(PhMeta::Description,
            "The right edge is followed by the left, as in a waveform. Off, it "
            "ends there.")
      .property("smooth", &Reads::smooth, &Reads::setSmooth)
      .meta(PhMeta::Description,
            "What lies between the pixels, rather than steps from one to the "
            "next.")
      .property("bipolar", &Reads::bipolar, &Reads::setBipolar)
      .meta(PhMeta::Description,
            "From -1, black, to 1, white, as a sound is. Off, from 0 to 1, as "
            "a knob is. A picture of floats has its numbers as they are.")
      .readOnlyProperty("status", &Reads::status)
      .meta(PhMeta::Description, "Whether it has a picture to read.");

  using Draws = PhSignalToImageNode;
  PhType<Draws>("SignalToImageNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Signal")
      .typeMeta(PhMeta::LiveOnly)
      .typeMeta(PhMeta::Label, "Signal to Image")
      .typeMeta(PhMeta::Description,
                "Sound drawn into a picture: in is how bright, and x and y are "
                "where, from 0 to 1 across it and down it. With nothing at x "
                "it goes across by itself, and with nothing at y a row further "
                "each time. Two sounds at x and y draw a figure. Three "
                "channels at in are red, green and blue.")
      .property("imageWidth", &Draws::imageWidth, &Draws::setImageWidth)
      .meta(PhMeta::Description, "How many pixels across.")
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, Draws::kLargest)
      .property("imageHeight", &Draws::imageHeight, &Draws::setImageHeight)
      .meta(PhMeta::Description, "How many pixels down.")
      .meta(PhMeta::Min, 1)
      .meta(PhMeta::Max, Draws::kLargest)
      .property("duration", &Draws::duration, &Draws::setDuration)
      .meta(PhMeta::Description,
            "How long once across is, with nothing at x. 0 is a pixel a "
            "sample.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 3600.0)
      .meta(PhMeta::Step, 0.01)
      .property("bipolar", &Draws::bipolar, &Draws::setBipolar)
      .meta(PhMeta::Description,
            "-1 is black, 0 grey and 1 white, as a sound is. Off, 0 is black.")
      .property("fill", &Draws::fill, &Draws::setFill)
      .meta(PhMeta::Description, "A line from each point to the next.")
      .property("fade", &Draws::fade, &Draws::setFade)
      .meta(PhMeta::Description,
            "How long what was drawn takes to fade, as on the screen of an "
            "oscilloscope. 0 leaves it there.")
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 3600.0)
      .meta(PhMeta::Step, 0.01)
      .property("scroll", &Draws::scroll, &Draws::setScroll)
      .meta(PhMeta::Description,
            "The newest row is always the lowest, and the others move up. Only "
            "with nothing at y.")
      .property("precise", &Draws::precise, &Draws::setPrecise)
      .meta(PhMeta::Description,
            "The numbers as they are, in 32-bit floats, for an Image Signal "
            "to read. Off, 8 bits, for looking at.");
}
