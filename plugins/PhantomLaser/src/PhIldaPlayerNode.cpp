#include "PhIldaPlayerNode.hpp"

#include <graph/PhGraphMeta.hpp>
#include <graph/PhGraphPort.hpp>
#include <reflection/PhReflection.hpp>
#include <render/PhDrawing.hpp>
#include "PhIlda.hpp"
#include "PhIldaResource.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <utility>

PhIldaPlayerNode::PhIldaPlayerNode() {
  setName("ILDA Player");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("frame", "number");
  addExecInput("restart");
  addOutput("drawing", "drawing");
  addOutput("frame", "number");
  addExecOutput("done");
}
PhIldaPlayerNode::~PhIldaPlayerNode() = default;

PhRef<PhIldaResource> PhIldaPlayerNode::animation() const { return _animation; }
void PhIldaPlayerNode::setAnimation(PhRef<PhIldaResource> animation) {
  if (_animation.shared() == animation.shared())
    return;
  _animation = animation.shared();
  rewind();
  notifyPropertyChanged("animation");
}
void PhIldaPlayerNode::setProjector(int projector) {
  projector = std::clamp(projector, 0, 255);
  if (_projector == projector)
    return;
  _projector = projector;
  take(_file);
  notifyPropertyChanged("projector");
}
void PhIldaPlayerNode::setFrameRate(float framesPerSecond) {
  if (!std::isfinite(framesPerSecond))
    return;
  framesPerSecond = std::clamp(framesPerSecond, 0.0f, 240.0f);
  if (_frameRate == framesPerSecond)
    return;
  _frameRate = framesPerSecond;
  notifyPropertyChanged("frameRate");
}
void PhIldaPlayerNode::setLoop(bool loop) {
  if (_loop == loop)
    return;
  _loop = loop;
  notifyPropertyChanged("loop");
}
void PhIldaPlayerNode::setSize(const PhVector2f &size) {
  const auto side = [](float value) {
    return std::isfinite(value) ? std::max(value, 1.0f) : 1000.0f;
  };
  const PhVector2f wanted{side(size.x()), side(size.y())};
  if (_size == wanted)
    return;
  _size = wanted;
  _shown = -1;
  notifyPropertyChanged("size");
}
void PhIldaPlayerNode::setLineWidth(float width) {
  width = std::isfinite(width) ? std::clamp(width, 0.1f, 1000.0f) : 2.0f;
  if (_lineWidth == width)
    return;
  _lineWidth = width;
  _shown = -1;
  notifyPropertyChanged("lineWidth");
}

void PhIldaPlayerNode::take(std::shared_ptr<const PhIldaFile> file) {
  _file = std::move(file);
  _frames.clear();
  _shown = -1;
  if (!_file)
    return;
  // Of a file for one, it is that one's, whichever that is.
  const std::vector<int> projectors = _file->projectors();
  _frames =
      _file->framesOf(projectors.size() == 1 ? projectors.front() : _projector);
}
void PhIldaPlayerNode::rewind() {
  _at = 0.0;
  _isOver = false;
}

void PhIldaPlayerNode::onStart() {
  rewind();
  _restartSeen = findInput("restart")->revision();
}

void PhIldaPlayerNode::onUpdate(double deltaTime) {
  // Not before there is something to see.
  if (!_frames.empty())
    _at += std::max(deltaTime, 0.0) * static_cast<double>(_frameRate);
}

void PhIldaPlayerNode::process() {
  std::shared_ptr<const PhIldaFile> file;
  if (auto *animation = _animation.get()) {
    animation->load();
    file = animation->file();
  }
  if (file != _file)
    take(std::move(file));
  if (const uint64_t restart = findInput("restart")->revision();
      std::exchange(_restartSeen, restart) != restart)
    rewind();

  if (_frames.empty()) {
    if (std::exchange(_shown, -2) != -2) {
      auto nothing = std::make_shared<PhDrawing>();
      nothing->parts();
      findOutput("drawing")->setValue(PhVariant(std::move(nothing)));
      findOutput("frame")->setValue(PhVariant());
    }
    const auto *animation = _animation.get();
    if (!animation)
      _status.info("Choose the ILDA Frames to play.");
    else if (_file)
      _status.warning(
          std::format("The file has nothing for projector {}, but for {}.",
                      _projector, animation->projectors()));
    else
      _status.report(
          {animation->status().severity, animation->status().message, {}});
    return;
  }

  const auto count = static_cast<double>(_frames.size());
  const PhVariant &chosen = findInput("frame")->value();
  const bool isChosen = chosen.isValid() && !chosen.isNull();
  double at = isChosen ? chosen.toDouble() : _at;
  // Steps of time add up to a little less than a whole frame now and then.
  at = std::isfinite(at) ? std::floor(at + 1e-6) : 0.0;
  if (_loop) {
    at -= std::floor(at / count) * count;
    if (!isChosen && _at >= count)
      _at = std::fmod(_at, count);
    _isOver = false;
  } else if (!isChosen && at >= count && !std::exchange(_isOver, true)) {
    findOutput("done")->setValue(PhVariant(++_done));
  }
  const int frame = static_cast<int>(std::clamp(at, 0.0, count - 1.0));
  _status.ok(std::format("Frame {} of {}.", frame + 1, _frames.size()));
  if (std::exchange(_shown, frame) == frame)
    return;

  auto drawing = std::make_shared<PhDrawing>();
  const float half = std::min(_size.x(), _size.y()) * 0.5f;
  PhDrawing::Pen pen;
  pen.width = _lineWidth;
  for (PhLaserLine &line : _file->lines(_frames[static_cast<size_t>(frame)])) {
    for (PhVector2f &p : line.points)
      p = {_size.x() * 0.5f + p.x() * half, _size.y() * 0.5f - p.y() * half};
    pen.closed = line.closed;
    pen.colors = line.colors.size() > 1 ? line.colors : std::vector<PhColor>{};
    drawing->line(line.points, line.colors.front(), pen);
  }
  drawing->parts(); // from here on it is read from any thread
  findOutput("drawing")->setValue(PhVariant(std::move(drawing)));
  findOutput("frame")->setValue(PhVariant(static_cast<double>(frame)));
}

PH_REGISTRATION {
  using T = PhIldaPlayerNode;
  PhType<T>("IldaPlayerNode")
      .module("Laser")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::Label, "ILDA Player")
      .typeMeta(PhMeta::Description,
                "Plays an ILDA file as drawings, for Laser Send or a layer. "
                "frame says which one is seen, from 0 on, instead of one "
                "after another; restart begins anew; done comes once without "
                "Loop, and the last one stays.")
      .property("animation", &T::animation, &T::setAnimation)
      .meta(PhMeta::Description, "The ILDA Frames asset to play.")
      .property("projector", &T::projector, &T::setProjector)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 255)
      .meta(PhMeta::Description,
            "Of a file for several projectors, which one's pictures.")
      .property("frameRate", &T::frameRate, &T::setFrameRate)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, 240.0f)
      .meta(PhMeta::Description,
            "How many pictures a second. The file does not say.")
      .property("loop", &T::loop, &T::setLoop)
      .property("size", &T::size, &T::setSize)
      .meta(PhMeta::Description,
            "How large the drawing is to be. The picture is the largest square "
            "in it. As it is, it fits Laser Send's.")
      .property("lineWidth", &T::lineWidth, &T::setLineWidth)
      .meta(PhMeta::Min, 0.1f)
      .meta(PhMeta::Description, "On a layer. A beam has its own.")
      .readOnlyProperty("status", &T::status)
      .meta(PhMeta::Transient);
}
