#include "text/PhTextStyles.hpp"

#include "text/PhVectorPainter.hpp"
#include <command/PhCommandServer.hpp>
#include <command/component/PhAddComponentCommand.hpp>
#include <command/component/PhRemoveComponentCommand.hpp>
#include <command/property/PhFontSetEdits.hpp>
#include <command/property/PhPropertyEditSession.hpp>
#include <core/PhCodePoints.hpp>
#include <core/PhVectorDocument.hpp>
#include <reflection/PhReflection.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/components/PhGlowLayerComponent.hpp>
#include <scene/composite/components/PhTextLayerComponent.hpp>
#include <scene/composite/components/PhTextOutlineLayerComponent.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <QImage>
#include <QPainter>
#include <QSize>
#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <utility>

namespace PhTextStyles {

namespace {

using Text = PhTextLayerComponent;
using Outline = PhTextOutlineLayerComponent;
using Glow = PhGlowLayerComponent;
using Fill = Text::Fill;
using Over = Text::GradientOver;

constexpr const char *kFontSize = "fontSize";
constexpr const char *kText = "text";
constexpr const char *kOutlines = "outlines";
constexpr const char *kGlow = "glow";
constexpr const char *kType = "__type";
// More of them than that are in no file that was made here.
constexpr size_t kMostOutlines = 32;

const PhNamedFiles &files() {
  static const PhNamedFiles all("textstyles", ".textstyle", "text style");
  return all;
}

// ── What is of a style ───────────────────────────────────────────────────────

// Of each component, what it has that no other one has for it: of a Text, what
// is no look is said by the text.
bool isLook(const PhObject &object, const PhPropertyInfo &property) {
  const std::string &name = property.name();
  if (property.isReadOnly())
    return false;
  if (dynamic_cast<const Text *>(&object))
    return name == "fill" || name == "color" || name == "fillGradient" ||
           name.starts_with("gradient") || name.starts_with("outline");
  return true;
}
// Those of its own type, and none that every component has.
template <typename F> void eachLook(PhObject &object, F &&f) {
  for (const PhPropertyInfo &property : object.typeInfo()->properties())
    if (isLook(object, property))
      f(property.name());
}

PhArchive savedOf(PhObject &object) {
  const PhArchive all = PhReflectionArchive::save(&object, object.typeInfo());
  PhArchive saved = PhArchive::object({{kType, object.typeInfo()->name()}});
  eachLook(object, [&](const std::string &name) {
    if (const PhArchive *value = all.find(name))
      saved[name] = *value;
  });
  return saved;
}
template <typename T> std::shared_ptr<T> madeOf(const PhArchive &saved) {
  auto made = std::make_shared<T>();
  PhTypeInfo *type = made->typeInfo();
  return saved.isObject() && saved.value(kType, "") == type->name() &&
                 PhReflectionArchive::load(made.get(), type, saved)
             ? made
             : nullptr;
}

// A style as components, for a text of some size.
struct Look {
  std::shared_ptr<Text> text;
  std::vector<std::shared_ptr<Outline>> outlines;
  std::shared_ptr<Glow> glow;
};
std::optional<Look> lookOf(const Style &style, float fontSize) {
  Look look;
  look.text = madeOf<Text>(style.text);
  if (!look.text || !(style.fontSize > 0.0f) || !std::isfinite(fontSize))
    return std::nullopt;
  const float times = fontSize / style.fontSize;
  look.text->setOutlineWidth(look.text->outlineWidth() * times);
  for (const PhArchive &saved : style.outlines) {
    auto outline = madeOf<Outline>(saved);
    if (!outline || look.outlines.size() == kMostOutlines)
      return std::nullopt;
    outline->setLineWidth(outline->lineWidth() * times);
    outline->setOffset(outline->offset() * times);
    look.outlines.push_back(std::move(outline));
  }
  if (!style.glow.isNull()) {
    look.glow = madeOf<Glow>(style.glow);
    if (!look.glow)
      return std::nullopt;
    look.glow->setRadius(std::min(look.glow->radius() * times, 1.0f));
  }
  return look;
}

float fontSizeOf(Text &text) {
  // Not one that a key has it be.
  return static_cast<float>(
      PhReflectionArchive::save(&text, text.typeInfo())
          .value(kFontSize, static_cast<double>(text.fontSize())));
}

// ── What there is to begin with ──────────────────────────────────────────────

PhColor color(uint32_t rgb, float opacity = 1.0f) {
  return {static_cast<float>(rgb >> 16 & 0xff) / 255.0f,
          static_cast<float>(rgb >> 8 & 0xff) / 255.0f,
          static_cast<float>(rgb & 0xff) / 255.0f, opacity};
}

// Made as somebody would make one, at a font size of 100.
class Maker {
public:
  using Stops = std::vector<PhGradientStop>;

  explicit Maker(const PhColor &fill) : _text(std::make_shared<Text>()) {
    _text->setFontSize(100);
    _text->setColor(fill);
    _layer.addComponent(_text);
  }
  // Down from the upper side of each letter: of each line then, where they are
  // beside one another, and of none of a whole column.
  explicit Maker(Stops fill, Over over = Over::Letters)
      : Maker(color(0xffffff)) {
    _text->setFill(Fill::Linear);
    _text->setFillGradient(PhGradient(std::move(fill)));
    _text->setGradientOver(over);
    _text->setGradientStart({0.5f, 1.0f});
    _text->setGradientEnd({0.5f, 0.0f});
  }
  // To the right instead.
  Maker &across() {
    _text->setGradientStart({0.0f, 0.5f});
    _text->setGradientEnd({1.0f, 0.5f});
    return *this;
  }
  Maker &hollow() {
    _text->setFill(Fill::None);
    return *this;
  }
  Maker &line(float width, const PhColor &of) {
    _text->setOutlineWidth(width);
    _text->setOutlineColor(of);
    _text->setOutlineBehind(true);
    return *this;
  }
  Maker &line(float width, Stops of) {
    line(width, color(0));
    _text->setOutlineFill(Fill::Linear);
    _text->setOutlineGradient(PhGradient(std::move(of)));
    _text->setOutlineGradientOver(Over::Letters);
    _text->setOutlineGradientStart({0.5f, 1.0f});
    _text->setOutlineGradientEnd({0.5f, 0.0f});
    return *this;
  }
  Maker &more(Outline::Style style, float width, const PhVector2f &offset,
              const PhColor &of) {
    auto outline = std::make_shared<Outline>();
    outline->setStyle(style);
    outline->setLineWidth(width);
    outline->setOffset(offset);
    outline->setLineColor(of);
    _layer.addComponent(outline);
    return *this;
  }
  Maker &more(float width, const PhColor &of) {
    return more(Outline::Style::Line, width, {0.0f, 0.0f}, of);
  }
  Maker &shadow(const PhVector2f &offset, const PhColor &of) {
    return more(Outline::Style::Shadow, 0.0f, offset, of);
  }
  Maker &extrusion(const PhVector2f &offset, const PhColor &of) {
    return more(Outline::Style::Extrusion, 0.0f, offset, of);
  }
  Maker &glow(float intensity, float threshold, float radius) {
    auto made = std::make_shared<Glow>();
    made->setIntensity(intensity);
    made->setThreshold(threshold);
    made->setRadius(radius);
    _layer.addComponent(made);
    return *this;
  }
  operator Style() { return of(_layer).value_or(Style()); }

private:
  PhLayer _layer{"Style"};
  std::shared_ptr<Text> _text;
};

std::vector<Preset> made() {
  const PhColor white = color(0xffffff), black = color(0x101014);
  return {
      {"Plain", Maker(white)},
      {"Outlined", Maker(white).line(10.0f, black)},
      {"Hollow", Maker(white).hollow().line(3.0f, white)},
      {"Double Line",
       Maker(color(0xe8344e)).line(8.0f, white).more(10.0f, color(0x8d1230))},
      {"Pop", Maker(color(0xffd91a))
                  .line(9.0f, color(0x2b1a5e))
                  .more(9.0f, white)
                  .shadow({5.0f, -6.0f}, color(0x2b1a5e))},
      {"Hard Shadow", Maker(white).shadow({6.0f, -6.0f}, color(0xff5a36))},
      {"Block", Maker(color(0xffe9c7))
                    .line(4.0f, color(0x7a2f1d))
                    .extrusion({12.0f, -12.0f}, color(0xd4552f))},
      {"Long Shadow",
       Maker(white).extrusion({60.0f, -60.0f}, color(0x000000, 0.28f))},
      {"Gold", Maker({{0.0f, color(0xfff7cf)},
                      {0.35f, color(0xf2c14b)},
                      {0.55f, color(0xa8701a)},
                      {0.75f, color(0xf6d06a)},
                      {1.0f, color(0xfff0b0)}})
                   .line(4.0f, Maker::Stops{{0.0f, color(0x8a5a12)},
                                            {0.5f, color(0xffe9a3)},
                                            {1.0f, color(0x5e3a08)}})
                   .extrusion({3.0f, -5.0f}, color(0x3f2604))},
      {"Chrome", Maker({{0.0f, color(0xf4f9ff)},
                        {0.3f, color(0x9fb4c8)},
                        {0.52f, color(0xe9f1f8)},
                        {0.55f, color(0x3c4a5a)},
                        {0.8f, color(0xa9bccd)},
                        {1.0f, color(0xffffff)}})
                     .line(4.0f, Maker::Stops{{0.0f, color(0xffffff)},
                                              {0.5f, color(0x4a5868)},
                                              {1.0f, color(0xdfe8f0)}})
                     .extrusion({3.0f, -5.0f}, color(0x1c242d))},
      {"Sunset", Maker({{0.0f, color(0xffd35c)},
                        {0.5f, color(0xff6f61)},
                        {1.0f, color(0x8a3ffc)}})},
      {"Rainbow", Maker({{0.0f, color(0xff4d4d)},
                         {0.2f, color(0xffa52e)},
                         {0.4f, color(0xffe54a)},
                         {0.6f, color(0x3fd77a)},
                         {0.8f, color(0x3fa9ff)},
                         {1.0f, color(0xa45bff)}},
                        Over::Text)
                      .across()},
      {"Ice", Maker({{0.0f, color(0xffffff)},
                     {0.55f, color(0xa8e6ff)},
                     {1.0f, color(0x3f8fe0)}})
                  .line(5.0f, color(0x1d4f91))
                  .more(5.0f, color(0xd9f4ff))},
      {"Fire", Maker({{0.0f, color(0xffe066)},
                      {0.5f, color(0xff8a1f)},
                      {1.0f, color(0xd81f0a)}})
                   .line(4.0f, color(0x5a0c02))
                   .glow(0.7f, 0.35f, 0.35f)},
      {"Neon Pink", Maker(color(0xffe3f6))
                        .line(5.0f, color(0xff2fb3))
                        .glow(1.2f, 0.2f, 0.45f)},
      {"Neon Blue", Maker(color(0xe2fbff))
                        .line(5.0f, color(0x18b7ff))
                        .glow(1.2f, 0.2f, 0.45f)},
  };
}

// ── Pictures ─────────────────────────────────────────────────────────────────

// Smaller and as large as it was again, which blurs it.
QImage blurred(const QImage &image, double by) {
  const double part = std::max(by, 1.0);
  const QSize small(std::max(qRound(image.width() / part), 1),
                    std::max(qRound(image.height() / part), 1));
  return image.scaled(small, Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
      .scaled(image.size(), Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

} // namespace

std::optional<Style> of(PhLayer &layer) {
  auto *text = layer.getComponent<Text>();
  if (!text)
    return std::nullopt;
  Style style{.fontSize = std::max(fontSizeOf(*text), 1.0f),
              .text = savedOf(*text)};
  for (Outline *outline : layer.getComponents<Outline>())
    if (outline->isEnabled())
      style.outlines.push_back(savedOf(*outline));
  if (auto *glow = layer.getEnabledComponent<Glow>())
    style.glow = savedOf(*glow);
  return style;
}

bool use(PhCommandServer *commands, PhLayer &layer, const Style &style) {
  auto *text = layer.getComponent<Text>();
  if (!text || text->isLockedInHierarchy())
    return false;
  const auto look = lookOf(style, fontSizeOf(*text));
  if (!look)
    return false;

  PhCommandGroupScope group(commands, 2, "Use Text Style");
  const auto isOurs = [](const PhComponent &component) {
    return !component.isLockedInHierarchy() &&
           !component.hasFlag(PhComponentFlag::OfModel);
  };
  std::vector<Outline *> outlines = layer.getComponents<Outline>();
  std::erase_if(outlines, [&](auto *outline) { return !isOurs(*outline); });
  auto *glow = layer.getComponent<Glow>();

  PhPropertyEditSession session;
  session.begin();
  const auto set = [&](PhComponent &to, PhComponent &like) {
    eachLook(like, [&](const std::string &name) {
      if (!to.isPropertyLocked(name))
        session.apply(commands, &to, name, like.getProperty(name));
    });
    session.apply(commands, &to, "enabled", PhVariant(true));
  };
  set(*text, *look->text);
  const size_t kept = std::min(outlines.size(), look->outlines.size());
  for (size_t i = 0; i < kept; ++i)
    set(*outlines[i], *look->outlines[i]);
  if (glow && look->glow && isOurs(*glow))
    set(*glow, *look->glow);
  session.end(commands);

  const auto placeOf = [&](const PhComponent &component) {
    const auto all = layer.nodeComponents();
    return static_cast<size_t>(std::ranges::find(all, &component) -
                               all.begin());
  };
  const auto run = [&](std::unique_ptr<PhCommand> command) {
    if (commands)
      commands->execute(std::move(command));
    else
      command->execute();
  };
  const auto take = [&](const PhComponent &component) {
    run(std::make_unique<PhRemoveComponentCommand>(&layer, placeOf(component)));
  };
  // Each around those before it, so that the next goes after the last one.
  const PhComponent *last = text;
  for (const Outline *outline : layer.getComponents<Outline>())
    last = outline;
  for (size_t i = kept; i < look->outlines.size(); ++i) {
    run(std::make_unique<PhAddComponentCommand>(&layer, look->outlines[i],
                                                placeOf(*last) + 1));
    last = look->outlines[i].get();
  }
  for (size_t i = kept; i < outlines.size(); ++i)
    take(*outlines[i]);
  if (glow && !look->glow && isOurs(*glow))
    take(*glow);
  else if (!glow && look->glow && layer.componentConflict(*look->glow).empty())
    run(std::make_unique<PhAddComponentCommand>(&layer, look->glow));
  return true;
}

const std::vector<Preset> &presets() {
  static const std::vector<Preset> all = made();
  return all;
}

std::vector<Saved> all() {
  return files().all([](const PhArchive &document) {
    const PhArchive *text = document.find(kText);
    return text && text->isObject();
  });
}

bool has(const std::string &name) { return files().has(name); }

std::optional<Style> read(const std::string &id) {
  const auto document = files().read(id);
  if (!document)
    return std::nullopt;
  Style style{.fontSize = document->value(kFontSize, 0.0f)};
  if (const PhArchive *text = document->find(kText))
    style.text = *text;
  if (const PhArchive *all = document->find(kOutlines); all && all->isArray())
    style.outlines = all->elements();
  if (const PhArchive *glow = document->find(kGlow))
    style.glow = *glow;
  // As one that is made here, whatever else the file has.
  const auto look = lookOf(style, style.fontSize);
  if (!look)
    return std::nullopt;
  style.text = savedOf(*look->text);
  for (size_t i = 0; i < look->outlines.size(); ++i)
    style.outlines[i] = savedOf(*look->outlines[i]);
  if (look->glow)
    style.glow = savedOf(*look->glow);
  return style;
}

std::string save(const Style &style, const std::string &name,
                 std::string &error) {
  PhArchive document = PhArchive::object(
      {{kFontSize, static_cast<double>(style.fontSize)}, {kText, style.text}});
  for (const PhArchive &outline : style.outlines)
    document[kOutlines].push(outline);
  if (!style.glow.isNull())
    document[kGlow] = style.glow;
  return files().write(std::move(document), name, error);
}

bool remove(const std::string &id) { return files().remove(id); }

Sample sampleOf(const PhLayer &layer) {
  constexpr size_t kMost = 4;
  Sample sample;
  auto *text = layer.getComponent<Text>();
  if (!text)
    return sample;
  sample.fonts = phFontSetOf(*text).value_or(PhFontSet());
  size_t count = 0;
  for (const char32_t each : phCodePoints(text->plainText())) {
    if (phIsSpace(each)) {
      // The first word, where that is a short one.
      if (count > 0)
        break;
      continue;
    }
    if (!phIsMark(each) && ++count > kMost)
      break;
    sample.text += phFromCodePoints(std::u32string_view(&each, 1));
  }
  return sample;
}

PhVectorDocument drawing(const Sample &sample, const Style &style) {
  const auto look = lookOf(style, 100.0f);
  if (!look)
    return {};
  PhLayer layer{"Sample"};
  Text &text = *look->text;
  text.setFont(sample.fonts.font);
  text.setFallbackFont(sample.fonts.fallbackFont);
  text.setFallbackSize(sample.fonts.fallbackSize);
  text.setFallbackOffset(sample.fonts.fallbackOffset);
  text.setFontSize(100);
  text.setText(sample.text.empty() ? "Abc" : sample.text);
  layer.addComponent(look->text);
  for (const auto &outline : look->outlines)
    layer.addComponent(outline);
  return text.drawing();
}

QImage picture(const Sample &sample, const Style &style, const QSize &size) {
  QImage image(size, QImage::Format_ARGB32_Premultiplied);
  image.fill(Qt::transparent);
  const PhVectorDocument document = drawing(sample, style);
  if (size.isEmpty() || document.root.children.empty())
    return image;
  // The letters are as large in each of them, as far as there is room.
  const double scale = std::min({0.84 * size.width() / document.size.x(),
                                 0.84 * size.height() / document.size.y(),
                                 0.58 * size.height() / 100.0});
  {
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.translate(size.width() * 0.5, size.height() * 0.5);
    painter.scale(scale, scale);
    painter.translate(-document.size.x() * 0.5, -document.size.y() * 0.5);
    phPaint(painter, document);
  }
  const auto look = lookOf(style, 100.0f);
  if (!look || !look->glow || !look->glow->glows())
    return image;
  // Of a canvas of 1080 lines.
  const double reach = look->glow->radius() * 100.0 * scale;
  QImage light = image;
  QPainter painter(&light);
  painter.setCompositionMode(QPainter::CompositionMode_Plus);
  painter.setOpacity(std::min(look->glow->intensity() * 0.5, 1.0));
  for (const double part : {0.15, 0.4, 1.0})
    painter.drawImage(0, 0, blurred(image, reach * part));
  return light;
}

} // namespace PhTextStyles