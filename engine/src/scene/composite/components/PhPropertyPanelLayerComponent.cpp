#include "scene/composite/components/PhPropertyPanelLayerComponent.hpp"

#include "PhEngine.hpp"
#include "command/property/PhPropertyEditSession.hpp"
#include "core/PhNode.hpp"
#include "core/PhObjectMeta.hpp"
#include "core/PhObjectRegistry.hpp"
#include "core/PhString.hpp"
#include "expression/PhObjectExpressions.hpp"
#include "graph/PhGraphValue.hpp"
#include "input/PhTextInput.hpp"
#include "math/PhExpression.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "render/PhPanelPainter.hpp"
#include "scene/PhPointerRouting.hpp"
#include "scene/PhSceneBoard.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/PhSceneObjectDirectory.hpp"
#include "scene/PhSceneRuntime.hpp"
#include "scene/PhSceneServer.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhRowScroll.hpp"
#include "scene/composite/components/PhTextEntry.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <format>
#include <map>
#include <optional>
#include <sstream>
#include <utility>

namespace {

using Phase = PhScenePointer::Phase;
using Clock = std::chrono::steady_clock;

// Which rows there are is looked at again after so many steps: a script's
// class is another, a list of choices is longer.
constexpr int kStepsBetweenLooks = 120;
// How long what was sent to another scene is shown before it is seen there.
constexpr auto kOnItsWay = std::chrono::milliseconds(1000);

// "frameRate" as a person reads it: "Frame Rate", as the editor's rows have it.
std::string wordsOf(std::string_view name) {
  while (name.size() > 1 && name.front() == '_')
    name.remove_prefix(1);
  std::string words;
  for (size_t i = 0; i < name.size(); ++i) {
    if (i > 0 && ((PhString::isAsciiLower(name[i - 1]) &&
                   PhString::isAsciiUpper(name[i])) ||
                  (PhString::isAsciiAlpha(name[i - 1]) &&
                   PhString::isAsciiDigit(name[i]))))
      words += ' ';
    words += i == 0 ? PhString::toAsciiUpper(name[i]) : name[i];
  }
  return words;
}

// A property as its row is laid out: what stays from step to step.
struct Field {
  enum class Kind {
    Shown, // nothing here changes it
    Switch,
    Number,
    Color,
    Choice,
    Text,
  };
  struct Choice {
    std::string value;
    std::string label;
  };
  std::string name;
  std::string label;
  std::string unit;
  std::string when; // the property it is only there with
  PhVariant equals;
  const PhPropertyInfo *info = nullptr;
  Kind kind = Kind::Shown;
  int parts = 1; // of a number
  bool whole = false;
  std::optional<double> low, high;
  double step = 0.0;
  int decimals = -1;
  std::vector<Choice> choices;
  std::string refers; // what an asset it has is called

  bool isRanged() const { return low && high && *low != *high; }
  double fitted(double value) const {
    if (step > 0.0) {
      const double from = low.value_or(0.0);
      value = from + std::round((value - from) / step) * step;
    }
    if (whole)
      value = std::round(value);
    if (low)
      value = std::max(value, *low);
    if (high)
      value = std::min(value, *high);
    return value;
  }
  std::string textOf(double value) const {
    std::string text;
    if (whole) {
      text = std::format("{:.0f}", value);
    } else if (decimals >= 0) {
      text = std::format("{:.{}f}", value, std::min(decimals, 9));
    } else if (std::abs(value) >= 1e6 ||
               (value != 0.0 && std::abs(value) < 1e-3)) {
      text = std::format("{:.3g}", value);
    } else {
      text = std::format("{:.3f}", value);
      text.erase(text.find_last_not_of('0') + 1);
      if (text.ends_with('.'))
        text.pop_back();
    }
    return unit.empty() || parts > 1 ? text : text + " " + unit;
  }
};

// What it is now.
struct Row {
  size_t field = 0;
  bool locked = false;
  std::array<double, 4> numbers{};
  int choice = -1;
  std::string text;

  bool operator==(const Row &) const = default;
};

const PhPropertyInfo *propertyOf(const PhTypeInfo *type,
                                 const std::string &name) {
  if (type)
    for (const PhTypeInfo *each : type->lineage())
      if (const auto *property =
              const_cast<PhTypeInfo *>(each)->findProperty(name))
        return property;
  return nullptr;
}

Field fieldOf(const std::string &name, const PhPropertyInfo *info,
              const PhVariant &value, const std::string &options) {
  Field field;
  field.name = name;
  field.info = info;
  field.label = wordsOf(name);
  if (info) {
    if (const std::string label = info->meta(PhMeta::Label); !label.empty())
      field.label = label;
    field.unit = info->meta(PhMeta::Unit);
    field.when = info->meta(PhMeta::EditorVisibleWhen);
    field.equals = info->meta(PhMeta::EditorVisibleEquals);
    if (info->states(PhMeta::Min))
      field.low = info->meta(PhMeta::Min);
    if (info->states(PhMeta::Max))
      field.high = info->meta(PhMeta::Max);
    field.step = std::max(0.0, info->meta(PhMeta::Step));
    if (info->states(PhMeta::Decimals))
      field.decimals = static_cast<int>(info->meta(PhMeta::Decimals));
    // Another object, or an asset: a picker's business, not a hand's in a show.
    if (info->refType() || info->elementRefType() ||
        !info->meta(PhMeta::Ref).empty())
      return field;
    if (const PhEnumInfo *names = info->enumInfo()) {
      if (names->isFlags())
        return field;
      field.kind = Field::Kind::Choice;
      for (const PhEnumValueInfo &each : names->values()) {
        const std::string label = each.meta(PhMeta::Label);
        field.choices.push_back(
            {each.name(), label.empty() ? wordsOf(each.name()) : label});
      }
      return field;
    }
  }
  if (!value.isValid() || value.isNull())
    return field;
  const bool whole = value.isInteger() && !value.isBool();
  if (!options.empty() && (value.isString() || whole)) {
    std::istringstream lines(options);
    for (std::string line; std::getline(lines, line);) {
      if (line.empty())
        continue;
      const size_t tab = line.find('\t');
      field.choices.push_back(
          tab == std::string::npos
              ? Field::Choice{line, line}
              : Field::Choice{line.substr(0, tab), line.substr(tab + 1)});
    }
    field.whole = whole;
    field.kind = Field::Kind::Choice;
    return field;
  }
  if (value.isBool()) {
    field.kind = Field::Kind::Switch;
  } else if (value.getAs<PhColor>()) {
    field.kind = Field::Kind::Color;
    field.parts = 4;
    field.decimals = 2;
    field.low = 0.0;
    field.high = 1.0;
  } else if (value.isNumeric()) {
    field.kind = Field::Kind::Number;
    field.whole = whole;
  } else if (value.isString()) {
    field.kind = Field::Kind::Text;
  } else if (!value.getAs<std::vector<PhVariant>>()) {
    if (const auto numbers = PhExpressionValue::from(value);
        numbers && numbers->width > 1) {
      field.kind = Field::Kind::Number;
      field.parts = numbers->width;
    }
  }
  return field;
}

// The value of a row with these numbers.
PhVariant valueOf(const Field &field, const std::array<double, 4> &numbers) {
  if (field.kind == Field::Kind::Color)
    return PhVariant(std::make_shared<PhColor>(
        static_cast<float>(numbers[0]), static_cast<float>(numbers[1]),
        static_cast<float>(numbers[2]), static_cast<float>(numbers[3])));
  if (field.whole)
    return PhVariant(static_cast<int64_t>(
        std::llround(std::clamp(numbers[0], -9.0e18, 9.0e18))));
  PhExpressionValue value;
  value.v = numbers;
  value.width = field.parts;
  return value.toVariant();
}

Row rowOf(const Field &field, size_t index, const PhVariant &value) {
  Row row;
  row.field = index;
  if (field.kind == Field::Kind::Choice) {
    row.text = field.info && field.info->enumInfo() && value.isNumeric()
                   ? field.info->enumInfo()->toString(value.toInteger())
                   : phValueText(value);
    for (size_t i = 0; i < field.choices.size(); ++i)
      if (field.choices[i].value == row.text) {
        row.choice = static_cast<int>(i);
        row.text = field.choices[i].label;
        break;
      }
  } else if (field.kind == Field::Kind::Number ||
             field.kind == Field::Kind::Color ||
             field.kind == Field::Kind::Switch) {
    if (const auto numbers = PhExpressionValue::from(value))
      row.numbers = numbers->v;
  } else if (field.info &&
             (field.info->refType() || field.info->elementRefType())) {
    row.text = field.refers;
  } else {
    row.text = phValueText(value);
  }
  return row;
}

// The object as this scene can read it: itself when it is one of this scene's,
// and otherwise what its own published of it last.
struct Source {
  PhObject *live = nullptr;
  std::shared_ptr<const PhSceneObjectDirectory> directory;
  const PhSceneObjectDirectoryEntry *entry = nullptr;
  std::string sceneId;

  explicit operator bool() const { return live || entry; }

  const PhTypeInfo *type() const {
    return live    ? live->typeInfo()
           : entry ? PhTypeRegistry::findType(entry->typeName)
                   : nullptr;
  }
  // A component has no name of its own as a rule: then it is what it is.
  std::string name() const {
    const std::string name = live ? live->name() : entry ? entry->name : "";
    const PhTypeInfo *kind = type();
    if (!kind || (!name.empty() && name != kind->name()))
      return name;
    std::string words = kind->name();
    for (const std::string_view ending : {"LayerComponent", "Component"})
      if (const size_t at = words.find(ending);
          at != std::string::npos && at > 0) {
        words.resize(at);
        break;
      }
    return wordsOf(words);
  }
  PhVariant value(const std::string &property) const {
    if (live)
      return PhPropertyEditSession::read(live, property);
    const auto found = entry->propertyValues.find(property);
    return found == entry->propertyValues.end() ? PhVariant() : found->second;
  }
  // Whether something else decides it, or nothing sets it.
  bool isLocked(const Field &field) const {
    if (field.kind == Field::Kind::Shown ||
        (field.info && field.info->isReadOnly()))
      return true;
    using Target = PhObjectExpressions::Target;
    if (live) {
      if (const auto *node = dynamic_cast<const PhNode *>(live);
          node && node->isPropertyLocked(field.name))
        return true;
      for (int part = 0; part < 4; ++part)
        if (PhObjectExpressions::isDriving(*live,
                                           field.name + "." + "xyzw"[part]))
          return true;
      return false;
    }
    return entry->lockedInHierarchy ||
           entry->unsupportedProperties.contains(field.name) ||
           std::ranges::any_of(entry->decidedProperties,
                               [&](const std::string &key) {
                                 return Target(key).property == field.name;
                               }) ||
           std::ranges::any_of(
               entry->expressions, [&](const PhSceneObjectExpression &each) {
                 return each.driving && Target(each.key).property == field.name;
               });
  }
};

struct Look {
  float letters = 0.0f;
  float each = 0.0f; // how high a row is
  PhRectf room;      // for the rows, under the header
  float label = 0.0f;
};

Look lookOf(const PhVector2f &size, float textSize, float rowHeight,
            bool header) {
  Look look;
  look.each = std::max(8.0f, rowHeight > 0.0f
                                 ? rowHeight
                                 : (textSize > 0.0f ? textSize : 16.0f) * 2.4f);
  look.letters =
      textSize > 0.0f ? textSize : std::min(look.each * 0.42f, 48.0f);
  const float top = header ? look.each : 4.0f;
  look.room = {10.0f, top, std::max(0.0f, size.x() - 20.0f),
               std::max(0.0f, size.y() - top - 4.0f)};
  look.label = look.room.width() * 0.38f;
  return look;
}

// How high the letters of texts beside each other are for all to fit, going by
// the one with the most: measuring is most of what a row costs.
float lettersFor(const PhPanelPainter &painter,
                 const std::vector<std::string> &texts, float width,
                 float height) {
  if (texts.size() < 2 || width <= 0.0f)
    return height;
  const float longest =
      painter
          .places(*std::ranges::max_element(texts, {}, &std::string::size),
                  height)
          .back();
  return longest > width ? height * width / longest : height;
}

bool sameValue(const PhVariant &a, const PhVariant &b) {
  if (a.isString() || b.isString())
    return phValueText(a) == phValueText(b);
  const auto x = PhExpressionValue::from(a), y = PhExpressionValue::from(b);
  if (!x || !y || x->width != y->width)
    return false;
  for (size_t i = 0; i < static_cast<size_t>(x->width); ++i)
    if (std::abs(x->v[i] - y->v[i]) > 1e-5 * std::max(1.0, std::abs(x->v[i])))
      return false;
  return true;
}

} // namespace

struct PhPropertyPanelLayerComponent::Impl {
  std::string target;
  std::vector<std::string> properties;
  bool header = true;
  float rowHeight = 0.0f;

  std::vector<Field> fields;
  std::vector<Row> rows;
  std::string title;
  bool found = false;
  // What the fields were made for.
  const PhTypeInfo *type = nullptr;
  std::string typeName;
  int steps = 0;
  bool stale = true;

  // Set in another scene, and not yet seen there.
  struct Sent {
    PhVariant value;
    Clock::time_point at;
  };
  std::map<std::string, Sent> sent;

  PhRowScroll scroll;
  // What each pointer has hold of.
  struct Hold {
    std::string name; // of the property; empty beside the rows' values
    int part = 0;
    PhVector2f from{0.0f, 0.0f};
    double begun = 0.0;
    float scrolled = 0.0f;
    enum class As { Undecided, Value, Scroll, Text } as = As::Undecided;
  };
  std::map<int, Hold> holds;

  PhTextEntry entry;
  std::string editing;
  // The keyboard, from the press on a text to its release.
  std::shared_ptr<PhTextSession> offered;

  void dropOffer() {
    if (const auto session = std::exchange(offered, nullptr))
      session->end();
  }

  Source source(const PhObject &self) const {
    Source source;
    if (target.empty())
      return source;
    if (const PhRef<PhObject> own = PhObjectRegistry::find(target);
        own.get() && own.affinity() == self.affinity()) {
      source.live = own.get();
      return source;
    }
    for (PhSceneBoard::SceneEntry &scene : PhSceneBoard::scenes())
      if (const auto *entry =
              scene.directory ? scene.directory->findObject(target) : nullptr) {
        source.directory = std::move(scene.directory);
        source.entry = entry;
        source.sceneId = std::move(scene.id);
        break;
      }
    return source;
  }

  void makeFields(const Source &source) {
    fields.clear();
    steps = 0;
    stale = false;
    type = source.type();
    typeName = type ? type->name() : std::string();
    if (!source)
      return;
    std::optional<PhSceneObjectDirectoryEntry> described;
    if (source.live)
      described = describeSceneObject(*source.live);
    const PhSceneObjectDirectoryEntry &all =
        described ? *described : *source.entry;
    for (const std::string &name :
         properties.empty() ? all.editableProperties : properties) {
      const auto options = all.propertyOptions.find(name);
      const PhPropertyInfo *info = propertyOf(type, name);
      if (properties.empty() && info && !info->meta(PhMeta::EditorVisible))
        continue;
      Field field =
          fieldOf(name, info, source.value(name),
                  options == all.propertyOptions.end() ? std::string()
                                                       : options->second);
      if (properties.empty() && field.kind == Field::Kind::Shown)
        continue;
      // One that is asked for is there whatever the others are.
      if (!properties.empty())
        field.when.clear();
      for (const PhSceneResourceReference &each : all.resourceReferences)
        if (each.propertyName == name)
          field.refers +=
              (field.refers.empty() ? "" : ", ") + each.resourceName;
      fields.push_back(std::move(field));
    }
  }

  std::vector<Row> read(const Source &source) {
    std::vector<Row> now;
    if (!source)
      return now;
    const auto time = Clock::now();
    for (size_t i = 0; i < fields.size(); ++i) {
      const Field &field = fields[i];
      if (!field.when.empty()) {
        const PhVariant answer = source.value(field.when);
        if (!answer.isValid() ||
            (field.equals.isValid() ? !(answer == field.equals)
                                    : !(answer.isBool() && answer.toBool())))
          continue;
      }
      PhVariant value = source.value(field.name);
      if (const auto it = sent.find(field.name); it != sent.end()) {
        if (time - it->second.at > kOnItsWay ||
            sameValue(it->second.value, value))
          sent.erase(it);
        else
          value = it->second.value;
      }
      Row row = rowOf(field, i, value);
      row.locked = !value.isValid() || source.isLocked(field) ||
                   // A line cannot hold it.
                   (field.kind == Field::Kind::Text &&
                    row.text.find('\n') != std::string::npos);
      now.push_back(std::move(row));
    }
    return now;
  }

  int rowNamed(const std::string &name) const {
    for (size_t i = 0; i < rows.size(); ++i)
      if (fields[rows[i].field].name == name)
        return static_cast<int>(i);
    return -1;
  }

  // Where the value of a row is worked with.
  PhRectf valueRect(const Look &look, int row) const {
    const float x = look.room.x() + look.label;
    return {x,
            look.room.y() + static_cast<float>(row) * look.each - scroll.at +
                3.0f,
            look.room.width() - look.label - (scroll.isNeeded() ? 8.0f : 0.0f),
            look.each - 6.0f};
  }
  // One number of it.
  PhRectf partRect(const Look &look, int row, int part) const {
    const Field &field = fields[rows[static_cast<size_t>(row)].field];
    PhRectf all = valueRect(look, row);
    const float swatch =
        field.kind == Field::Kind::Color ? all.height() + 4.0f : 0.0f;
    const float gap = 4.0f;
    const auto many = static_cast<float>(field.parts);
    const float wide = (all.width() - swatch - gap * (many - 1.0f)) / many;
    return {all.x() + swatch + static_cast<float>(part) * (wide + gap), all.y(),
            std::max(1.0f, wide), all.height()};
  }
  // Few and short enough to be beside each other.
  static bool isSpread(const Field &field) {
    size_t longest = 0;
    for (const Field::Choice &each : field.choices)
      longest = std::max(longest, each.label.size());
    return field.choices.size() <= 4 && longest * field.choices.size() <= 20;
  }

  // Sets it where it is. The row shows it from here on.
  void write(const PhObject &self, const std::string &name,
             const PhVariant &value) {
    const Source to = source(self);
    if (to.live) {
      PhPropertyEditSession::applyDirect(to.live, name, value);
      return;
    }
    auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
    const auto runtime = to.entry && scenes
                             ? scenes->findRuntimeForSceneId(to.sceneId)
                             : nullptr;
    if (!runtime)
      return;
    sent[name] = {value, Clock::now()};
    runtime->postPropertyEdit(
        0,
        [id = target, name,
         value](PhScene &scene) -> std::optional<PhScenePropertyEdit> {
          PhObject *object = scene.findObjectById(id);
          if (!object)
            return std::nullopt;
          return PhScenePropertyEdit{PhRef<PhObject>(object), name, value};
        },
        nullptr, /*enforceLock=*/false);
  }

  // One number of a row, wherever the pointer has moved it.
  void move(const PhObject &self, const Look &look, const Hold &hold,
            const PhVector2f &at) {
    const int index = rowNamed(hold.name);
    if (index < 0)
      return;
    Row &row = rows[static_cast<size_t>(index)];
    const Field field = fields[row.field];
    if (row.locked)
      return;
    const auto part = static_cast<size_t>(hold.part);
    double value = 0.0;
    if (field.isRanged()) {
      const PhRectf rect = partRect(look, index, hold.part);
      const double along = std::clamp(
          static_cast<double>((at.x() - rect.x()) / rect.width()), 0.0, 1.0);
      value = *field.low + along * (*field.high - *field.low);
    } else {
      // A hundred pixels are half of it again, or fifty steps.
      const double by = field.step > 0.0 ? field.step * 0.5
                        : field.whole
                            ? 0.2
                            : std::max(1.0, std::abs(hold.begun)) * 0.005;
      value = hold.begun + static_cast<double>(at.x() - hold.from.x()) * by;
    }
    value = field.fitted(value);
    if (value == row.numbers[part])
      return;
    // ⚠️ Kept in the row at once: another finger may move another part of it
    // before the next step reads it back.
    row.numbers[part] = value;
    write(self, field.name, valueOf(field, row.numbers));
  }
};

PhPropertyPanelLayerComponent::PhPropertyPanelLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhPropertyPanelLayerComponent::~PhPropertyPanelLayerComponent() = default;

const std::string &PhPropertyPanelLayerComponent::target() const {
  return _impl->target;
}
void PhPropertyPanelLayerComponent::setTarget(const std::string &id) {
  if (_impl->target == id)
    return;
  // What was typed is the last one's.
  finish(true);
  _impl->dropOffer();
  _impl->target = id;
  _impl->stale = true;
  // ⚠️ Until the next step reads the new one's: a press on the old would set
  // the new.
  _impl->rows.clear();
  _impl->sent.clear();
  _impl->holds.clear();
  _impl->scroll.at = 0.0f;
  touch();
  notifyPropertyChanged("target");
}

const std::vector<std::string> &
PhPropertyPanelLayerComponent::properties() const {
  return _impl->properties;
}
void PhPropertyPanelLayerComponent::setProperties(
    const std::vector<std::string> &names) {
  if (_impl->properties == names)
    return;
  _impl->properties = names;
  _impl->stale = true;
  touch();
  notifyPropertyChanged("properties");
}

bool PhPropertyPanelLayerComponent::header() const { return _impl->header; }
void PhPropertyPanelLayerComponent::setHeader(bool header) {
  if (_impl->header == header)
    return;
  _impl->header = header;
  touch();
  notifyPropertyChanged("header");
}

float PhPropertyPanelLayerComponent::rowHeight() const {
  return _impl->rowHeight;
}
void PhPropertyPanelLayerComponent::setRowHeight(float pixels) {
  pixels = std::isfinite(pixels) ? std::max(0.0f, pixels) : 0.0f;
  if (_impl->rowHeight == pixels)
    return;
  _impl->rowHeight = pixels;
  touch();
  notifyPropertyChanged("rowHeight");
}

std::vector<std::string> PhPropertyPanelLayerComponent::rows() const {
  std::vector<std::string> names;
  for (const Row &row : _impl->rows)
    names.push_back(_impl->fields[row.field].name);
  return names;
}

PhRectf
PhPropertyPanelLayerComponent::rowRect(const std::string &property) const {
  const int row = _impl->rowNamed(property);
  const auto *node = layer();
  if (row < 0 || !node)
    return {};
  return _impl->valueRect(
      lookOf(node->size(), textSize(), _impl->rowHeight, _impl->header), row);
}

void PhPropertyPanelLayerComponent::onUpdateContent() {
  Impl &my = *_impl;
  const Source source = my.source(*this);
  const PhTypeInfo *type = source.type();
  const bool other =
      my.stale || static_cast<bool>(source) != my.found || type != my.type;
  if (other || ++my.steps >= kStepsBetweenLooks)
    my.makeFields(source);
  if (other)
    touch();
  std::vector<Row> rows = my.read(source);
  const bool found = static_cast<bool>(source);
  std::string title = label().empty() ? source.name() : label();
  if (rows != my.rows || found != my.found || title != my.title) {
    my.rows = std::move(rows);
    my.found = found;
    my.title = std::move(title);
    touch();
  }
  if (my.entry.isOpen())
    if (const int row = my.rowNamed(my.editing);
        row < 0 || my.rows[static_cast<size_t>(row)].locked) {
      finish(false);
      my.dropOffer();
    }
  if (const auto *node = layer()) {
    const Look look = lookOf(node->size(), textSize(), my.rowHeight, my.header);
    const float before = my.scroll.at;
    const float most = my.scroll.most();
    my.scroll.measure(static_cast<float>(my.rows.size()) * look.each,
                      look.room.height());
    if (my.scroll.at != before || my.scroll.most() != most)
      touch();
  }
  PhControlLayerComponent::onUpdateContent();
}

void PhPropertyPanelLayerComponent::pointed(const PhLayerPointer &pointer) {
  using Hold = Impl::Hold;
  Impl &my = *_impl;
  const Look look = lookOf(pointer.size, textSize(), my.rowHeight, my.header);
  if (pointer.phase == Phase::Scroll) {
    if (my.scroll.to(my.scroll.at - pointer.scroll.y() * look.each * 1.5f))
      touch();
    return;
  }

  if (pointer.phase == Phase::Press) {
    Hold hold;
    hold.from = pointer.at;
    hold.scrolled = my.scroll.at;
    int index = -1;
    if (look.room.contains(pointer.at)) {
      index = static_cast<int>(std::floor(
          (pointer.at.y() - look.room.y() + my.scroll.at) / look.each));
      if (index < 0 || index >= static_cast<int>(my.rows.size()))
        index = -1;
    }
    const Row *row =
        index >= 0 ? &my.rows[static_cast<size_t>(index)] : nullptr;
    const Field *field = row ? &my.fields[row->field] : nullptr;
    const bool on =
        row && !row->locked && pointer.at.x() >= my.valueRect(look, index).x();
    if (on) {
      hold.name = field->name;
      for (int part = 1; part < field->parts; ++part)
        if (pointer.at.x() >= my.partRect(look, index, part).x())
          hold.part = part;
      hold.begun = row->numbers[static_cast<size_t>(hold.part)];
    }
    const bool isText = on && field->kind == Field::Kind::Text;
    if (my.entry.isOpen()) {
      if (isText && my.editing == hold.name) {
        hold.as = Hold::As::Text;
        if (my.entry.press(pointer.pointer, pointer.at.x(), isSecondPress()))
          touch();
      } else {
        // ⚠️ May set anything, so that the rows are others.
        finish(true);
      }
    }
    if (!isText)
      my.dropOffer();
    my.holds[pointer.pointer] = std::move(hold);
    return;
  }

  const auto held = my.holds.find(pointer.pointer);
  if (held == my.holds.end())
    return;
  Hold &hold = held->second;

  if (pointer.phase == Phase::Move) {
    const float dx = pointer.at.x() - hold.from.x();
    const float dy = pointer.at.y() - hold.from.y();
    if (hold.as == Hold::As::Undecided &&
        std::hypot(dx, dy) > PhRowScroll::kStill) {
      // Along the row it is the value's, across the rows it scrolls.
      const int index = my.rowNamed(hold.name);
      const Field::Kind kind =
          index < 0 ? Field::Kind::Shown
                    : my.fields[my.rows[static_cast<size_t>(index)].field].kind;
      const bool isNumber =
          kind == Field::Kind::Number || kind == Field::Kind::Color;
      hold.as =
          isNumber && (!my.scroll.isNeeded() || std::abs(dx) >= std::abs(dy))
              ? Hold::As::Value
              : Hold::As::Scroll;
      if (hold.as == Hold::As::Scroll)
        my.dropOffer();
      else
        // Without what it took to tell, or it jumps by that.
        hold.from.x() +=
            std::clamp(dx, -PhRowScroll::kStill, PhRowScroll::kStill);
    }
    if (hold.as == Hold::As::Value) {
      const Hold now = hold;
      my.move(*this, look, now, pointer.at);
      touch();
    } else if (hold.as == Hold::As::Scroll) {
      if (my.scroll.to(hold.scrolled - dy))
        touch();
    } else if (hold.as == Hold::As::Text &&
               my.entry.drag(pointer.pointer, pointer.at.x())) {
      touch();
    }
    return;
  }

  const Hold last = hold;
  my.holds.erase(held);
  if (last.as == Hold::As::Text)
    my.entry.letGo(pointer.pointer);
  if (last.as != Hold::As::Undecided)
    return;
  const int index =
      pointer.phase == Phase::Release ? my.rowNamed(last.name) : -1;
  if (index < 0 || my.rows[static_cast<size_t>(index)].locked) {
    my.dropOffer();
    return;
  }
  // A tap.
  Row &row = my.rows[static_cast<size_t>(index)];
  const Field field = my.fields[row.field];
  const PhRectf rect = my.valueRect(look, index);
  touch();
  switch (field.kind) {
  case Field::Kind::Shown:
    break;
  case Field::Kind::Switch:
    row.numbers[0] = row.numbers[0] != 0.0 ? 0.0 : 1.0;
    my.write(*this, field.name, PhVariant(row.numbers[0] != 0.0));
    break;
  case Field::Kind::Number:
  case Field::Kind::Color:
    if (field.isRanged())
      my.move(*this, look, last, last.from);
    break;
  case Field::Kind::Choice: {
    const int many = static_cast<int>(field.choices.size());
    if (many == 0)
      break;
    const float along = (last.from.x() - rect.x()) / rect.width();
    int to = 0;
    if (Impl::isSpread(field))
      to = std::clamp(static_cast<int>(along * static_cast<float>(many)), 0,
                      many - 1);
    else if (row.choice < 0)
      to = 0;
    else
      to = (row.choice + (along < 0.5f ? many - 1 : 1)) % many;
    if (to == row.choice)
      break;
    row.choice = to;
    const Field::Choice &choice = field.choices[static_cast<size_t>(to)];
    row.text = choice.label;
    my.write(*this, field.name, PhVariant(choice.value));
    break;
  }
  case Field::Kind::Text:
    if (!my.offered)
      break;
    my.editing = field.name;
    my.entry.begin(std::exchange(my.offered, nullptr), row.text);
    {
      PhTextEntry::Look line;
      line.room = {rect.x() + 6.0f, rect.y(), rect.width() - 12.0f,
                   rect.height()};
      line.height = look.letters;
      my.entry.place(this->look(), row.text, line);
    }
    my.entry.press(pointer.pointer, last.from.x(), false);
    my.entry.letGo(pointer.pointer);
    break;
  }
}

// ── What is typed ───────────────────────────────────────────────────────────

bool PhPropertyPanelLayerComponent::isTyping() const {
  return _impl->entry.isOpen();
}

bool PhPropertyPanelLayerComponent::takesText() const {
  return _impl->entry.isOpen() || _impl->offered ||
         std::ranges::any_of(_impl->rows, [&](const Row &row) {
           return !row.locked &&
                  _impl->fields[row.field].kind == Field::Kind::Text;
         });
}

void PhPropertyPanelLayerComponent::finish(bool keep) {
  Impl &my = *_impl;
  if (!my.entry.isOpen())
    return;
  my.dropOffer();
  // For the next of the texts, if it is one that was pressed.
  my.offered = my.entry.release();
  const std::string name = std::exchange(my.editing, {});
  touch();
  if (keep)
    typedAt(name, my.entry.text());
}

void PhPropertyPanelLayerComponent::beginTyping(
    std::shared_ptr<PhTextSession> session) {
  finish(true);
  _impl->dropOffer();
  _impl->offered = std::move(session);
}

void PhPropertyPanelLayerComponent::endTyping(
    const std::shared_ptr<PhTextSession> &session) {
  if (_impl->entry.isOf(session))
    finish(true);
  if (_impl->offered == session)
    _impl->dropOffer();
}

void PhPropertyPanelLayerComponent::onTextInput(const PhTextInput &input) {
  const PhTextEntry::Did did = _impl->entry.type(input);
  if (did == PhTextEntry::Did::Nothing)
    return;
  touch();
  if (did == PhTextEntry::Did::Changed)
    return;
  finish(did == PhTextEntry::Did::Accepted);
  _impl->dropOffer();
}

std::vector<PhControlLayerComponent::TextPlace>
PhPropertyPanelLayerComponent::textPlaces() const {
  std::vector<TextPlace> places;
  const auto *node = layer();
  if (!node)
    return places;
  const Look look =
      lookOf(node->size(), textSize(), _impl->rowHeight, _impl->header);
  for (size_t i = 0; i < _impl->rows.size(); ++i) {
    const Row &row = _impl->rows[i];
    const Field &field = _impl->fields[row.field];
    if (row.locked || field.kind != Field::Kind::Text)
      continue;
    const PhRectf rect = _impl->valueRect(look, static_cast<int>(i));
    // ⚠️ One that is scrolled out of sight is there too, with no room: a panel
    // without any place would be all one text.
    places.push_back(
        {field.name,
         rect.intersects(look.room) ? rect.intersected(look.room) : PhRectf{},
         row.text});
  }
  return places;
}

void PhPropertyPanelLayerComponent::typedAt(const std::string &place,
                                            const std::string &text) {
  const int index = _impl->rowNamed(place);
  if (index < 0)
    return;
  Row &row = _impl->rows[static_cast<size_t>(index)];
  if (row.locked || row.text == text ||
      _impl->fields[row.field].kind != Field::Kind::Text)
    return;
  row.text = text;
  touch();
  _impl->write(*this, place, PhVariant(text));
}

void PhPropertyPanelLayerComponent::onStop() {
  // Not kept: a scene that stops goes back to what it was.
  _impl->entry.end();
  _impl->editing.clear();
  _impl->dropOffer();
  _impl->holds.clear();
  _impl->sent.clear();
  PhControlLayerComponent::onStop();
}

// ── How it looks ────────────────────────────────────────────────────────────

void PhPropertyPanelLayerComponent::paint(PhPanelPainter &painter,
                                          const PhVector2f &size) const {
  Impl &my = *_impl;
  const float round = std::min(8.0f, std::min(size.x(), size.y()) * 0.18f);
  painter.rect({0.0f, 0.0f, size.x(), size.y()}, background(), round);
  const Look look = lookOf(size, textSize(), my.rowHeight, my.header);
  const PhColor faint = mix(background(), textColor(), 0.55f);
  const PhColor groove = mix(background(), textColor(), 0.12f);
  if (my.header) {
    painter.text(my.title, {look.room.x(), 0.0f, look.room.width(), look.each},
                 look.letters, textColor(), PhTextAlign::Left);
    painter.rect({look.room.x(), look.each - 1.0f, look.room.width(), 1.0f},
                 mix(background(), textColor(), 0.25f));
  }
  if (my.rows.empty()) {
    painter.text(my.target.empty() ? "No object is chosen"
                 : !my.found       ? "The object is not there"
                                   : "Nothing to set here",
                 look.room, look.letters, faint);
    return;
  }
  if (look.room.isEmpty())
    return;
  painter.clipTo(look.room);
  const float radius = 5.0f;
  for (size_t i = 0; i < my.rows.size(); ++i) {
    const Row &row = my.rows[i];
    const Field &field = my.fields[row.field];
    const int index = static_cast<int>(i);
    const PhRectf rect = my.valueRect(look, index);
    if (!rect.intersects(look.room))
      continue;
    painter.text(field.label,
                 {look.room.x(), rect.y(), look.label - 8.0f, rect.height()},
                 look.letters, row.locked ? faint : textColor(),
                 PhTextAlign::Left);
    const PhColor ink = row.locked ? faint : textColor();
    const PhColor on = row.locked ? mix(background(), color(), 0.4f) : color();
    const PhColor onInk = background().withAlpha(1.0f);
    switch (field.kind) {
    case Field::Kind::Switch: {
      const bool is = row.numbers[0] != 0.0;
      const float high = std::min(rect.height(), look.letters * 1.5f);
      const float wide = std::min(high * 1.8f, rect.width());
      const float y = rect.y() + (rect.height() - high) * 0.5f;
      painter.rect({rect.x(), y, wide, high},
                   is ? on : mix(background(), textColor(), 0.2f), high * 0.5f);
      painter.disc({is ? rect.x() + wide - high * 0.5f : rect.x() + high * 0.5f,
                    y + high * 0.5f},
                   high * 0.5f - 2.5f, ink);
      break;
    }
    case Field::Kind::Color:
    case Field::Kind::Number: {
      if (field.kind == Field::Kind::Color) {
        const auto of = [&](size_t part) {
          return static_cast<float>(row.numbers[part]);
        };
        const float side = rect.height();
        painter.rect({rect.x(), rect.y(), side, side}, groove, radius);
        painter.rect({rect.x(), rect.y(), side, side},
                     {of(0), of(1), of(2), of(3)}, radius);
      }
      std::vector<std::string> texts;
      for (int part = 0; part < field.parts; ++part)
        texts.push_back(field.textOf(row.numbers[static_cast<size_t>(part)]));
      const float letters =
          lettersFor(painter, texts, my.partRect(look, index, 0).width() - 8.0f,
                     look.letters);
      for (int part = 0; part < field.parts; ++part) {
        const PhRectf cell = my.partRect(look, index, part);
        const double value = row.numbers[static_cast<size_t>(part)];
        painter.rect(cell, groove, radius);
        if (field.isRanged()) {
          const auto along = static_cast<float>(std::clamp(
              (value - *field.low) / (*field.high - *field.low), 0.0, 1.0));
          painter.rect(
              {cell.x(), cell.y(), cell.width() * along, cell.height()},
              mix(background(), on, 0.6f), radius);
        }
        painter.text(
            texts[static_cast<size_t>(part)],
            {cell.x() + 4.0f, cell.y(), cell.width() - 8.0f, cell.height()},
            letters, ink);
      }
      break;
    }
    case Field::Kind::Choice: {
      painter.rect(rect, groove, radius);
      if (!Impl::isSpread(field)) {
        const float arrow = std::min(rect.height(), rect.width() * 0.2f);
        if (!row.locked) {
          painter.text("<", {rect.x(), rect.y(), arrow, rect.height()},
                       look.letters, faint);
          painter.text(
              ">",
              {rect.x() + rect.width() - arrow, rect.y(), arrow, rect.height()},
              look.letters, faint);
        }
        painter.text(row.text,
                     {rect.x() + arrow, rect.y(), rect.width() - arrow * 2.0f,
                      rect.height()},
                     look.letters, ink);
        break;
      }
      const float wide =
          rect.width() /
          static_cast<float>(std::max<size_t>(1, field.choices.size()));
      std::vector<std::string> texts;
      for (const Field::Choice &each : field.choices)
        texts.push_back(each.label);
      const float letters =
          lettersFor(painter, texts, wide - 6.0f, look.letters);
      for (size_t c = 0; c < field.choices.size(); ++c) {
        const PhRectf cell{rect.x() + static_cast<float>(c) * wide, rect.y(),
                           wide, rect.height()};
        const bool is = static_cast<int>(c) == row.choice;
        if (is)
          painter.rect(cell, on, radius);
        painter.text(
            field.choices[c].label,
            {cell.x() + 3.0f, cell.y(), cell.width() - 6.0f, cell.height()},
            letters, is ? onInk : ink);
      }
      break;
    }
    case Field::Kind::Text: {
      const bool typing = my.entry.isOpen() && my.editing == field.name;
      painter.rect(rect, groove, radius);
      if (typing)
        painter.frame(rect, 2.0f, color(), radius);
      PhTextEntry::Look line;
      line.room = {rect.x() + 6.0f, rect.y(), rect.width() - 12.0f,
                   rect.height()};
      line.height = look.letters;
      line.text = ink;
      line.selected = mix(background(), color(), 0.55f);
      line.caret = color();
      if (typing)
        my.entry.paint(painter, size, line);
      else
        painter.text(row.text, line.room, line.height, ink, PhTextAlign::Left);
      break;
    }
    case Field::Kind::Shown:
      painter.text(row.text.empty() ? "-" : row.text, rect, look.letters, faint,
                   PhTextAlign::Left);
      break;
    }
  }
  if (my.scroll.isNeeded())
    painter.rect(my.scroll.bar({look.room.x(), look.room.y(),
                                look.room.width() + 6.0f, look.room.height()}),
                 textColor().withAlpha(0.45f), 2.0f);
  painter.clipNoMore();
}

PH_REGISTRATION {
  PhType<PhPropertyPanelLayerComponent>("PropertyPanelLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhControlLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Property Panel")
      .typeMeta(PhMeta::PresetCategory, "Control")
      .property("target", &PhPropertyPanelLayerComponent::target,
                &PhPropertyPanelLayerComponent::setTarget)
      .meta(PhMeta::Ref, "object")
      .meta(PhMeta::Description,
            "The object whose properties these are: a node, or a component on "
            "one, of any scene that is open.")
      .property("properties", &PhPropertyPanelLayerComponent::properties,
                &PhPropertyPanelLayerComponent::setProperties)
      .meta(PhMeta::Description,
            "The names of those to show, in this order, such as \"opacity\". "
            "Empty for all that a hand can set here.")
      .property("header", &PhPropertyPanelLayerComponent::header,
                &PhPropertyPanelLayerComponent::setHeader)
      .meta(PhMeta::Description, "The label on top, or the object's name.")
      .property("rowHeight", &PhPropertyPanelLayerComponent::rowHeight,
                &PhPropertyPanelLayerComponent::setRowHeight)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Description, "0 goes by the size of the letters.")
      .method("rows", &PhPropertyPanelLayerComponent::rows)
      .meta(PhMeta::ReadOnly);
}
