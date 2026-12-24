#include "PhLaserNodes.hpp"

#include <core/PhObjectMeta.hpp>
#include <graph/PhGraphPort.hpp>
#include <reflection/PhReflection.hpp>
#include <render/PhDrawing.hpp>
#include <render/PhPanelPainter.hpp>
#include <resource/font/PhFontResource.hpp>
#include <resource/vector/PhSvgResource.hpp>
#include "PhLaserMirrors.hpp"
#include "PhLaserOutputResource.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <iterator>
#include <utility>

namespace {

PhVector2f fitted(const PhVector2f &size) {
  const auto side = [](float value) {
    return std::isfinite(value) ? std::max(value, 1.0f) : 1000.0f;
  };
  return {side(size.x()), side(size.y())};
}

bool hasText(const PhDrawing &drawing) {
  PhDrawing own = drawing;
  return std::ranges::any_of(own.parts(), [](const auto &marks) {
    return std::ranges::any_of(*marks, [](const PhDrawing::Mark &mark) {
      return mark.kind == PhDrawing::Mark::Kind::Text;
    });
  });
}

} // namespace

// --- Laser Send --------------------------------------------------------------

PhLaserSendNode::PhLaserSendNode() {
  setName("Laser Send");
  // Though nothing changed: the projector goes dark when it hears no more.
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addInput("drawing", "drawing");
  addOutput("points", "number");
  addOutput("refresh", "number");
}
PhLaserSendNode::~PhLaserSendNode() {
  if (auto *device = _device.get())
    device->takeBack(this);
}

PhRef<PhLaserOutputResource> PhLaserSendNode::device() const { return _device; }
void PhLaserSendNode::setDevice(PhRef<PhLaserOutputResource> device) {
  if (_device.shared() == device.shared())
    return;
  if (auto *before = _device.get())
    before->takeBack(this);
  _device = device.shared();
  notifyPropertyChanged("device");
}
PhRef<PhSvgResource> PhLaserSendNode::picture() const { return _picture; }
void PhLaserSendNode::setPicture(PhRef<PhSvgResource> picture) {
  if (_picture.shared() == picture.shared())
    return;
  _picture = picture.shared();
  notifyPropertyChanged("picture");
}
PhRef<PhFontResource> PhLaserSendNode::font() const { return _font; }
void PhLaserSendNode::setFont(PhRef<PhFontResource> font) {
  if (_font.shared() == font.shared())
    return;
  _font = font.shared();
  notifyPropertyChanged("font");
}
void PhLaserSendNode::setSize(const PhVector2f &size) {
  const PhVector2f wanted = fitted(size);
  if (_size == wanted)
    return;
  _size = wanted;
  _lines.reset();
  notifyPropertyChanged("size");
}

void PhLaserSendNode::setDrawsMiddle(bool draws) {
  if (_drawsMiddle == draws)
    return;
  _drawsMiddle = draws;
  _lines.reset();
  notifyPropertyChanged("drawsMiddle");
}

void PhLaserSendNode::onStop() {
  if (auto *device = _device.get())
    device->takeBack(this);
  PhGraphNode::onStop();
}

void PhLaserSendNode::process() {
  auto *device = _device.get();
  std::shared_ptr<const PhDrawing> drawing =
      findInput("drawing")->value().getAs<PhDrawing>();
  std::shared_ptr<const PhSvgResource::Drawing> picture;
  if (auto *svg = _picture.get()) {
    svg->load();
    picture = svg->drawing();
  }
  std::shared_ptr<const PhFontFace> face;
  if (drawing && (drawing == _drawn ? _face != nullptr : hasText(*drawing))) {
    if (auto *font = _font.get()) {
      font->load();
      face = font->face();
    } else {
      face = PhPanelPainter::systemFace();
    }
    if (face && !face->isReady())
      face.reset();
  }
  if (!_lines || drawing != _drawn || picture != _pictured || face != _face) {
    auto lines = std::make_shared<PhLaserLines>();
    if (face != _face)
      _middles.clear();
    if (picture)
      *lines = phLaserLinesOf(picture->picture, _drawsMiddle);
    if (drawing) {
      PhLaserLines more = phLaserLinesOf(*drawing, _size, face.get(),
                                         _drawsMiddle ? &_middles : nullptr);
      lines->insert(lines->end(), std::make_move_iterator(more.begin()),
                    std::make_move_iterator(more.end()));
    }
    _lines = std::move(lines);
    _drawn = std::move(drawing);
    _pictured = std::move(picture);
    _face = std::move(face);
  }
  if (device) {
    device->show(this, _lines);
    findOutput("points")->setValue(
        static_cast<double>(device->plan()->points.size()));
    findOutput("refresh")->setValue(static_cast<double>(device->refresh()));
    const PhDiagnostic how = device->status();
    if (how.severity == PhSeverity::Ok || how.severity == PhSeverity::Info)
      _status.ok(std::format("{} lines sent.", _lines->size()));
    else
      _status.report({how.severity, how.message, {}});
  } else {
    findOutput("points")->setValue(PhVariant());
    findOutput("refresh")->setValue(PhVariant());
    _status.info("Choose the Laser Output to draw with.");
  }
}

// --- Laser Preview -----------------------------------------------------------

PhLaserPreviewNode::PhLaserPreviewNode() {
  setName("Laser Preview");
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("drawing", "drawing");
}
PhLaserPreviewNode::~PhLaserPreviewNode() = default;

PhRef<PhLaserOutputResource> PhLaserPreviewNode::device() const {
  return _device;
}
void PhLaserPreviewNode::setDevice(PhRef<PhLaserOutputResource> device) {
  if (_device.shared() == device.shared())
    return;
  _device = device.shared();
  notifyPropertyChanged("device");
}
void PhLaserPreviewNode::setSize(const PhVector2f &size) {
  const PhVector2f wanted = fitted(size);
  if (_size == wanted)
    return;
  _size = wanted;
  _stale = true;
  notifyPropertyChanged("size");
}
void PhLaserPreviewNode::setLineWidth(float width) {
  width = std::isfinite(width) ? std::clamp(width, 0.1f, 1000.0f) : 2.0f;
  if (_lineWidth == width)
    return;
  _lineWidth = width;
  _stale = true;
  notifyPropertyChanged("lineWidth");
}
void PhLaserPreviewNode::setShowsJumps(bool shows) {
  if (_showsJumps == shows)
    return;
  _showsJumps = shows;
  _stale = true;
  notifyPropertyChanged("showsJumps");
}
void PhLaserPreviewNode::setLag(float milliseconds) {
  milliseconds =
      std::isfinite(milliseconds) ? std::clamp(milliseconds, 0.0f, 10.0f) : 0;
  if (_lag == milliseconds)
    return;
  _lag = milliseconds;
  _stale = true;
  notifyPropertyChanged("lag");
}

void PhLaserPreviewNode::process() {
  auto *device = _device.get();
  std::vector<PhLaserPoint> points;
  if (device)
    points =
        phLaserMirrored(device->preview(), device->pointRate(), _lag * 0.001f);
  if (!_stale && points == _shown)
    return;
  _stale = false;
  _shown = std::move(points);

  auto drawing = std::make_shared<PhDrawing>();
  const float half = std::min(_size.x(), _size.y()) * 0.5f;
  const auto place = [&](const PhLaserPoint &point) {
    return PhVector2f{_size.x() * 0.5f + point.x * half,
                      _size.y() * 0.5f - point.y * half};
  };
  // On the way to a point there is the light of that point.
  constexpr PhColor kJump{0.35f, 0.35f, 0.35f, 1.0f};
  PhDrawing::Pen jump;
  jump.width = std::max(_lineWidth * 0.5f, 0.5f);
  PhDrawing::Pen line;
  line.width = _lineWidth;
  std::vector<PhVector2f> way;
  std::vector<PhColor> colors;
  bool lit = false;
  const auto end = [&] {
    if (lit && !way.empty()) {
      line.colors = colors;
      drawing->line(way, colors.front(), line);
    } else if (!lit && _showsJumps && way.size() > 1) {
      drawing->line(way, kJump, jump);
    }
    way.clear();
    colors.clear();
  };
  const auto go = [&](const PhLaserPoint &to, const PhColor &color) {
    const PhVector2f at = place(to);
    // It waits at corners.
    if (!way.empty() && way.back() == at && colors.back() == color)
      return;
    way.push_back(at);
    colors.push_back(color);
  };
  for (size_t i = 0; i < _shown.size(); ++i) {
    const PhLaserPoint &point = _shown[i];
    const PhColor color(point.r, point.g, point.b);
    if (point.isLit() != lit || i == 0) {
      end();
      lit = point.isLit();
      if (i > 0)
        go(_shown[i - 1], color);
    }
    go(point, color);
  }
  end();
  drawing->parts(); // from here on it is read from any thread
  findOutput("drawing")->setValue(PhVariant(std::move(drawing)));
}

PH_REGISTRATION {
  PhType<PhLaserSendNode>("LaserSendNode")
      .module("Laser")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::Label, "Laser Send")
      .typeMeta(PhMeta::Description,
                "Has a laser projector draw a drawing or an SVG: lines as they "
                "go, and what is filled as the line around it or along its "
                "middle.")
      .property("device", &PhLaserSendNode::device, &PhLaserSendNode::setDevice)
      .meta(PhMeta::Description, "The Laser Output asset to draw with.")
      .property("picture", &PhLaserSendNode::picture,
                &PhLaserSendNode::setPicture)
      .meta(PhMeta::Description, "An SVG to draw as well, as large as fits.")
      .property("font", &PhLaserSendNode::font, &PhLaserSendNode::setFont)
      .meta(PhMeta::Description, "Of the texts; one of the system's if none.")
      .property("size", &PhLaserSendNode::size, &PhLaserSendNode::setSize)
      .meta(PhMeta::Description,
            "How large the drawing is, in its own units. Its longer side is "
            "all of the picture's.")
      .property("drawsMiddle", &PhLaserSendNode::drawsMiddle,
                &PhLaserSendNode::setDrawsMiddle)
      .meta(PhMeta::Label, "Center Lines")
      .meta(PhMeta::Description,
            "Letters, and all that looks like a thick line in the SVG, as one "
            "line along the middle. What is wide is still the line around it.")
      .readOnlyProperty("status", &PhLaserSendNode::status)
      .meta(PhMeta::Transient);

  PhType<PhLaserPreviewNode>("LaserPreviewNode")
      .module("Laser")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::Label, "Laser Preview")
      .typeMeta(PhMeta::Description,
                "What a Laser Output draws, as a drawing for Show Drawing, "
                "armed or not.")
      .property("device", &PhLaserPreviewNode::device,
                &PhLaserPreviewNode::setDevice)
      .meta(PhMeta::Description, "The Laser Output asset to look at.")
      .property("size", &PhLaserPreviewNode::size, &PhLaserPreviewNode::setSize)
      .meta(PhMeta::Description,
            "How large the drawing is to be. All that the projector reaches is "
            "the largest square in it.")
      .property("lineWidth", &PhLaserPreviewNode::lineWidth,
                &PhLaserPreviewNode::setLineWidth)
      .meta(PhMeta::Min, 0.1f)
      .property("showsJumps", &PhLaserPreviewNode::showsJumps,
                &PhLaserPreviewNode::setShowsJumps)
      .meta(PhMeta::Description, "The dark ways between the lines, in grey.")
      .property("lag", &PhLaserPreviewNode::lag, &PhLaserPreviewNode::setLag)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, 10.0f)
      .meta(PhMeta::Description,
            "As mirrors would draw it that are so many milliseconds behind, to "
            "see what the waits at corners and ends do. 0 is exactly as they "
            "are told.");
}
