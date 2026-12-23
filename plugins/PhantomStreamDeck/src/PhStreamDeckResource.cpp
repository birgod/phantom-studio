#include "PhStreamDeckResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhHostClock.hpp>
#include <core/PhLog.hpp>
#include <font/PhFontFace.hpp>
#include <reflection/PhReflection.hpp>
#include <render/PhPanelPainter.hpp>
#include <resource/font/PhFontResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include "PhStreamDeckDrawing.hpp"
#include "PhStreamDeckHid.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <format>
#include <map>
#include <mutex>
#include <string_view>
#include <system_error>
#include <utility>

namespace {

using Clock = PhDeviceResource::Clock;
using Kind = PhStreamDeckEvent::Kind;
using Place = PhStreamDeckPlace;

// Of a graph that was held up.
constexpr size_t kHistory = 256;
// How long it listens before it looks whether there is something to show.
constexpr auto kListen = std::chrono::milliseconds(10);
constexpr double kClick = 0.02; // of a dial, in an expression
constexpr int kMostNumber = 64;

// A picture as an asset gives it: a file, or its pixels when it has none.
struct Source {
  std::string path;
  std::shared_ptr<const PhImage> image;
};

struct Shown {
  const void *owner = nullptr;
  Place place = Place::Key;
  int number = 0;
  PhStreamDeckShown what;
};

// "key3": its kind and its number.
struct Named {
  Kind kind = Kind::Key;
  int number = 0;
};
constexpr std::pair<std::string_view, Kind> kControls[] = {
    {"key", Kind::Key}, {"dial", Kind::DialTurn}, {"press", Kind::DialPress}};

std::optional<Named> controlNamed(std::string_view name) {
  for (const auto &[prefix, kind] : kControls) {
    if (!name.starts_with(prefix))
      continue;
    const std::string_view digits = name.substr(prefix.size());
    int number = 0;
    const auto read =
        std::from_chars(digits.data(), digits.data() + digits.size(), number);
    if (read.ec == std::errc() && read.ptr == digits.data() + digits.size() &&
        number >= 1 && number <= kMostNumber)
      return Named{kind, number};
  }
  return std::nullopt;
}

std::string inWords(const PhStreamDeckEvent &event) {
  switch (event.kind) {
  case Kind::Key:
    return std::format("Key {} {}", event.number,
                       event.value ? "pressed" : "released");
  case Kind::DialPress:
    return std::format("Dial {} {}", event.number,
                       event.value ? "pressed" : "released");
  case Kind::DialTurn:
    return std::format("Dial {} turned {:+}", event.number, event.value);
  case Kind::Tap:
    return "Strip tapped";
  case Kind::Hold:
    return "Strip held";
  case Kind::Swipe:
    return "Strip swiped";
  }
  return {};
}

} // namespace

bool PhStreamDeckKey::operator==(const PhStreamDeckKey &other) const {
  return place == other.place && number == other.number && text == other.text &&
         color == other.color && textColor == other.textColor &&
         image.get() == other.image.get();
}

struct PhStreamDeckResource::Impl {
  mutable std::mutex mutex;
  std::string deck;
  float brightness = 0.7f;
  bool showsPresses = true;
  std::shared_ptr<PhFontResource> font;
  std::vector<PhStreamDeckKey> keys;
  std::vector<Source> sources; // of the keys' pictures, one for each
  std::vector<Shown> shown;
  // Rises with everything above that is seen on the deck.
  uint64_t version = 1;
  std::shared_ptr<PhStreamDeckHid> hid = PhStreamDeckHid::ofSystem();

  std::shared_ptr<PhStreamDeckSensor> sensor =
      std::make_shared<PhStreamDeckSensor>("Stream Deck", kHistory);
  std::map<std::pair<Kind, int>, double> values;
  PhControlDeviceResource::Moved moved;
  std::string lastEvent;
  uint64_t sequence = 0;
  int stripParts = 0;

  bool isHeld(int key) const {
    const auto found = values.find({Kind::Key, key});
    return found != values.end() && found->second > 0.0;
  }

  void take(const PhStreamDeckEvent &event) {
    const std::lock_guard lock(mutex);
    const std::pair which{event.kind, event.number};
    if (event.kind == Kind::Key || event.kind == Kind::DialPress)
      values[which] = event.value;
    else if (event.kind == Kind::DialTurn)
      values[which] =
          std::clamp(values[which] + event.value * kClick, 0.0, 1.0);
    if (event.kind == Kind::Key && showsPresses)
      ++version;
    for (const auto &[prefix, kind] : kControls)
      if (kind == event.kind && event.value != 0) {
        moved.name = std::format("{}{}", prefix, event.number);
        ++moved.count;
      }
    lastEvent = inWords(event);
    PhStreamDeckFrame frame;
    frame.stamp.sequence = ++sequence;
    frame.stamp.hostTimeNs = PhHostClock::now();
    frame.event = event;
    sensor->publish(std::move(frame));
  }

  // Under the lock. Nothing when nobody says what is there. `source` is the
  // asset's picture, when it is that one that shows.
  std::optional<PhStreamDeckLook> lookOf(Place place, int number,
                                         Source &source) const {
    std::optional<PhStreamDeckLook> look;
    for (size_t i = 0; i < keys.size(); ++i)
      if (keys[i].place == place && keys[i].number == number) {
        look = PhStreamDeckLook{keys[i].text, keys[i].color, keys[i].textColor};
        source = i < sources.size() ? sources[i] : Source{};
      }
    for (const Shown &each : shown) {
      if (each.place != place || each.number != number)
        continue;
      if (!look)
        look.emplace();
      if (each.what.text)
        look->text = *each.what.text;
      if (each.what.color)
        look->color = *each.what.color;
      if (each.what.image) {
        look->image = each.what.image;
        source = {};
      }
    }
    return look;
  }

  // Under the lock.
  Shown &shownBy(const void *owner, Place place, int number) {
    for (Shown &each : shown)
      if (each.owner == owner && each.place == place && each.number == number)
        return each;
    return shown.emplace_back(Shown{owner, place, number, {}});
  }
};

namespace {

class DeckDriver final : public PhDeviceResource::Driver {
public:
  DeckDriver(std::shared_ptr<PhStreamDeckResource::Impl> impl, PhStatus &status,
             const PhStreamDeckHid::Info &info, const PhStreamDeckModel &model,
             std::unique_ptr<PhStreamDeckHid::Deck> deck)
      : _impl(std::move(impl)), _status(status), _name(info.name()),
        _model(model), _deck(std::move(deck)), _reader(model),
        _onKeys(static_cast<size_t>(model.keys())) {}

  ~DeckDriver() override {
    for (const PhStreamDeckEvent &event : _reader.letGo())
      _impl->take(event);
    _deck->sendFeature(PhStreamDeckReports::logo(_model));
  }

  std::string describe() const override { return _name; }

  bool pump(std::chrono::milliseconds budget) override {
    return show() && listen(std::min(budget, kListen));
  }

private:
  struct Wanted {
    std::optional<PhStreamDeckLook> look;
    Source source;
  };

  bool gone() {
    _status.error(_name + " is not plugged in any more.");
    return false;
  }

  bool listen(std::chrono::milliseconds most) {
    std::array<uint8_t, 512> report{};
    for (;;) {
      const int size = _deck->read(report, most);
      if (size < 0)
        return gone();
      if (size == 0)
        return true;
      for (const PhStreamDeckEvent &event :
           _reader.read({report.data(), static_cast<size_t>(size)}))
        _impl->take(event);
      most = std::chrono::milliseconds(0); // what else there is already
    }
  }

  // What changed since it was last looked.
  bool show() {
    std::vector<Wanted> keys(_onKeys.size());
    std::vector<Wanted> strip(
        _model.stripWidth > 0 ? static_cast<size_t>(_model.parts()) + 1 : 0);
    std::shared_ptr<PhFontResource> font;
    int percent = 0;
    {
      const std::lock_guard lock(_impl->mutex);
      font = _impl->font;
      percent = static_cast<int>(std::lround(_impl->brightness * 100.0f));
      if (_impl->version == _version && (!font || font->face() == _face))
        return true;
      _version = _impl->version;
      for (size_t i = 0; i < keys.size(); ++i) {
        const int number = static_cast<int>(i) + 1;
        Wanted &one = keys[i];
        one.look = _impl->lookOf(Place::Key, number, one.source);
        if (_impl->showsPresses && _impl->isHeld(number)) {
          if (!one.look)
            one.look.emplace();
          one.look->framed = true;
        }
      }
      for (size_t i = 0; i < strip.size(); ++i)
        strip[i].look =
            _impl->lookOf(Place::Strip, static_cast<int>(i), strip[i].source);
    }

    const auto face = font && font->isFaceReady()
                          ? font->face()
                          : PhPanelPainter::systemFace();
    const bool otherFace = face != _drawnWith;
    _drawnWith = face;
    _face = font ? font->face() : nullptr;

    if (percent != _percent) {
      if (_model.keyWidth > 0 &&
          !_deck->sendFeature(PhStreamDeckReports::brightness(_model, percent)))
        return gone();
      _percent = percent;
    }

    if (_model.keyWidth > 0)
      for (size_t i = 0; i < keys.size(); ++i) {
        // One that nobody spoke of is dark: the deck comes with its logo.
        const PhStreamDeckLook look =
            whole(keys[i]).value_or(PhStreamDeckLook{});
        if (_onKeys[i] == look && !(otherFace && !look.text.empty()))
          continue;
        if (!showKey(static_cast<int>(i) + 1, look))
          return gone();
        _onKeys[i] = look;
        // A press meanwhile is heard now, not after the last picture.
        if (!listen(std::chrono::milliseconds(0)))
          return false;
      }

    if (!strip.empty()) {
      std::vector<std::optional<PhStreamDeckLook>> looks;
      for (Wanted &one : strip)
        looks.push_back(whole(one));
      if (!_onStrip || *_onStrip != looks || otherFace) {
        if (!showStrip(looks))
          return gone();
        _onStrip = std::move(looks);
      }
    }
    return true;
  }

  // With the picture its asset names.
  std::optional<PhStreamDeckLook> whole(Wanted &wanted) {
    if (!wanted.look || wanted.look->image)
      return wanted.look;
    if (wanted.source.path.empty()) {
      wanted.look->image = wanted.source.image;
      return wanted.look;
    }
    const auto [found, isNew] = _files.try_emplace(wanted.source.path);
    if (isNew) {
      auto image = std::make_shared<PhImage>();
      if (PhReadImage(wanted.source.path, *image))
        found->second = std::move(image);
      else
        PH_LOG_WARN("{}: cannot read {}", _name, wanted.source.path);
    }
    wanted.look->image = found->second;
    return wanted.look;
  }

  bool showKey(int key, const PhStreamDeckLook &look) {
    if (key > _model.pictureKeys()) {
      const PhColor &color = look.framed ? look.textColor : look.color;
      return _deck->sendFeature(PhStreamDeckReports::plainKeyColor(
          key, PhColor::floatToByte(color.r), PhColor::floatToByte(color.g),
          PhColor::floatToByte(color.b)));
    }
    const PhImage picture = phDrawStreamDeckLook(
        look, _model.keyWidth, _model.keyHeight, _drawnWith.get());
    return send(PhStreamDeckReports::keyPicture(
        _model, key, PhStreamDeckReports::encode(_model, picture)));
  }

  // All of it, and the parts that have something of their own over that.
  bool showStrip(const std::vector<std::optional<PhStreamDeckLook>> &looks) {
    PhImage canvas = phDrawStreamDeckLook(looks[0].value_or(PhStreamDeckLook{}),
                                          _model.stripWidth, _model.stripHeight,
                                          _drawnWith.get());
    const int width = _model.stripWidth / _model.parts();
    for (size_t i = 1; i < looks.size(); ++i)
      if (looks[i])
        phPlaceStreamDeckPicture(canvas,
                                 phDrawStreamDeckLook(*looks[i], width,
                                                      _model.stripHeight,
                                                      _drawnWith.get()),
                                 static_cast<int>(i - 1) * width);
    return send(PhStreamDeckReports::stripPicture(
        _model, PhStreamDeckReports::encode(_model, canvas)));
  }

  bool send(const std::vector<std::vector<uint8_t>> &reports) {
    return std::ranges::all_of(
        reports, [&](const auto &report) { return _deck->write(report); });
  }

  const std::shared_ptr<PhStreamDeckResource::Impl> _impl;
  PhStatus &_status;
  const std::string _name;
  const PhStreamDeckModel &_model;
  const std::unique_ptr<PhStreamDeckHid::Deck> _deck;
  PhStreamDeckReader _reader;

  // What is on it.
  uint64_t _version = 0;
  int _percent = -1;
  std::shared_ptr<const PhFontFace> _face; // the font asset's
  std::shared_ptr<const PhFontFace> _drawnWith;
  std::vector<std::optional<PhStreamDeckLook>> _onKeys;
  std::optional<std::vector<std::optional<PhStreamDeckLook>>> _onStrip;
  std::map<std::string, std::shared_ptr<const PhImage>> _files;
};

} // namespace

PhStreamDeckResource::PhStreamDeckResource() : _impl(std::make_shared<Impl>()) {
  setSensors({_impl->sensor});
}

PhStreamDeckResource::~PhStreamDeckResource() { stopDriver(); }

std::unique_ptr<PhDeviceResource::Driver>
PhStreamDeckResource::openDriver(std::string &why) {
  std::shared_ptr<PhStreamDeckHid> hid;
  std::string wanted;
  {
    const std::lock_guard lock(_impl->mutex);
    hid = _impl->hid;
    wanted = _impl->deck;
  }
  const auto decks = hid->list();
  const auto found =
      wanted.empty()
          ? decks.begin()
          : std::ranges::find(decks, wanted, &PhStreamDeckHid::Info::name);
  if (found == decks.end()) {
    why = wanted.empty() ? "No Stream Deck is plugged in."
                         : wanted + " is not plugged in.";
    return nullptr;
  }
  auto deck = hid->open(*found, why);
  if (!deck)
    return nullptr;
  const PhStreamDeckModel &model = *PhStreamDeckModel::of(found->product);
  {
    const std::lock_guard lock(_impl->mutex);
    _impl->stripParts = model.parts();
  }
  return std::make_unique<DeckDriver>(_impl, statusReporter(), *found, model,
                                      std::move(deck));
}

void PhStreamDeckResource::onEnable() {
  readImages();
  PhControlDeviceResource::onEnable();
}

// On the thread of the assets it asks; the files are read on the device's.
void PhStreamDeckResource::readImages() {
  std::vector<Source> sources;
  for (const PhStreamDeckKey &key : keys()) {
    Source source;
    if (const auto image = key.image.shared()) {
      source.path = image->sourcePath();
      if (source.path.empty())
        source.image = image->image();
    }
    sources.push_back(std::move(source));
  }
  const std::lock_guard lock(_impl->mutex);
  _impl->sources = std::move(sources);
  ++_impl->version;
}

// ── Settings ───────────────────────────────────────────────────────────────

std::string PhStreamDeckResource::deck() const {
  const std::lock_guard lock(_impl->mutex);
  return _impl->deck;
}
void PhStreamDeckResource::setDeck(const std::string &name) {
  {
    const std::lock_guard lock(_impl->mutex);
    if (_impl->deck == name)
      return;
    _impl->deck = name;
  }
  restartDriver();
  notifyPropertyChanged("deck");
}

std::string PhStreamDeckResource::deckOptions() const {
  std::shared_ptr<PhStreamDeckHid> hid;
  {
    const std::lock_guard lock(_impl->mutex);
    hid = _impl->hid;
  }
  std::string options;
  for (const auto &info : hid->list())
    options += (options.empty() ? "" : "\n") + info.name();
  return options;
}

float PhStreamDeckResource::brightness() const {
  const std::lock_guard lock(_impl->mutex);
  return _impl->brightness;
}
void PhStreamDeckResource::setBrightness(float brightness) {
  brightness = std::clamp(brightness, 0.0f, 1.0f);
  {
    const std::lock_guard lock(_impl->mutex);
    if (_impl->brightness == brightness)
      return;
    _impl->brightness = brightness;
    ++_impl->version;
  }
  notifyPropertyChanged("brightness");
}

bool PhStreamDeckResource::showsPresses() const {
  const std::lock_guard lock(_impl->mutex);
  return _impl->showsPresses;
}
void PhStreamDeckResource::setShowsPresses(bool shows) {
  {
    const std::lock_guard lock(_impl->mutex);
    if (_impl->showsPresses == shows)
      return;
    _impl->showsPresses = shows;
    ++_impl->version;
  }
  notifyPropertyChanged("showsPresses");
}

PhRef<PhFontResource> PhStreamDeckResource::font() const {
  const std::lock_guard lock(_impl->mutex);
  return _impl->font;
}
void PhStreamDeckResource::setFont(PhRef<PhFontResource> font) {
  {
    const std::lock_guard lock(_impl->mutex);
    if (_impl->font == font.shared())
      return;
    _impl->font = font.shared();
    ++_impl->version;
  }
  notifyPropertyChanged("font");
}

std::vector<PhStreamDeckKey> PhStreamDeckResource::keys() const {
  const std::lock_guard lock(_impl->mutex);
  return _impl->keys;
}
void PhStreamDeckResource::setKeys(const std::vector<PhStreamDeckKey> &keys) {
  {
    const std::lock_guard lock(_impl->mutex);
    if (_impl->keys == keys)
      return;
    _impl->keys = keys;
    for (PhStreamDeckKey &key : _impl->keys)
      key.number = std::clamp(key.number, 0, kMostNumber);
  }
  readImages();
  notifyPropertyChanged("keys");
}

void PhStreamDeckResource::setHid(std::shared_ptr<PhStreamDeckHid> hid) {
  {
    const std::lock_guard lock(_impl->mutex);
    _impl->hid = std::move(hid);
  }
  restartDriver();
}

// ── Shown by others ────────────────────────────────────────────────────────

void PhStreamDeckResource::show(const void *owner, PhStreamDeckPlace place,
                                int number, const PhStreamDeckShown &shown) {
  const std::lock_guard lock(_impl->mutex);
  // The last one is the one seen.
  std::erase_if(_impl->shown, [&](const Shown &each) {
    return each.owner == owner && each.place == place && each.number == number;
  });
  if (!shown.isEmpty())
    _impl->shown.push_back({owner, place, number, shown});
  ++_impl->version;
}

void PhStreamDeckResource::withdraw(const void *owner) {
  const std::lock_guard lock(_impl->mutex);
  if (std::erase_if(_impl->shown,
                    [&](const Shown &each) { return each.owner == owner; }) > 0)
    ++_impl->version;
}

void PhStreamDeckResource::setKeyText(int key, const std::string &text) {
  const std::lock_guard lock(_impl->mutex);
  _impl->shownBy(this, Place::Key, key).what.text = text;
  ++_impl->version;
}

void PhStreamDeckResource::setKeyColor(int key, const PhColor &color) {
  const std::lock_guard lock(_impl->mutex);
  _impl->shownBy(this, Place::Key, key).what.color = color;
  ++_impl->version;
}

void PhStreamDeckResource::clearKey(int key) {
  show(this, Place::Key, key, {});
}

// ── Heard ──────────────────────────────────────────────────────────────────

bool PhStreamDeckResource::isHeld(int key) const {
  const std::lock_guard lock(_impl->mutex);
  return _impl->isHeld(key);
}

int PhStreamDeckResource::stripParts() const {
  const std::lock_guard lock(_impl->mutex);
  return _impl->stripParts;
}

std::string PhStreamDeckResource::lastEvent() const {
  const std::lock_guard lock(_impl->mutex);
  return _impl->lastEvent;
}

bool PhStreamDeckResource::hasControl(const std::string &name) const {
  return controlNamed(name).has_value();
}

std::optional<double>
PhStreamDeckResource::controlValue(const std::string &name) const {
  const auto named = controlNamed(name);
  if (!named)
    return std::nullopt;
  const std::lock_guard lock(_impl->mutex);
  const auto found = _impl->values.find({named->kind, named->number});
  return found == _impl->values.end() ? std::nullopt
                                      : std::optional(found->second);
}

PhControlDeviceResource::Moved PhStreamDeckResource::lastMoved() const {
  const std::lock_guard lock(_impl->mutex);
  return _impl->moved;
}

PH_REGISTRATION {
  PhEnum<PhStreamDeckPlace>("StreamDeckPlace")
      .module("StreamDeck")
      .value("Key", PhStreamDeckPlace::Key)
      .value("Strip", PhStreamDeckPlace::Strip);

  using K = PhStreamDeckKey;
  PhType<K>("StreamDeckKey")
      .module("StreamDeck")
      .constructor<>()
      .typeMeta(PhMeta::Description,
                "What is on a key of a Stream Deck, or on its strip.")
      .property("place", &K::place)
      .meta(PhMeta::Description,
            "A key, or the strip that a Stream Deck + and a Neo have.")
      .property("number", &K::number)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, kMostNumber)
      .meta(PhMeta::Description,
            "Which key: 1 is the first at the top left. Of the strip, the "
            "part above that dial, or 0 for all of it.")
      .property("text", &K::text)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description, "As large as it fits.")
      .property("color", &K::color)
      .meta(PhMeta::Description, "Behind the picture and the text.")
      .property("textColor", &K::textColor)
      .property("image", &K::image)
      .meta(PhMeta::Description, "Fills the key; the text is over it.");

  using R = PhStreamDeckResource;
  PhType<R>("StreamDeckResource")
      .module("StreamDeck")
      .constructor<>()
      .base<PhControlDeviceResource>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::AssetIcon, "adjustments")
      .typeMeta(PhMeta::Label, "Stream Deck")
      .typeMeta(PhMeta::Description,
                "An Elgato Stream Deck: its keys, dials and touch strip into a "
                "graph, and a text, a colour and a picture on each key.")
      .method("deckOptions", &R::deckOptions)
      .property("deck", &R::deck, &R::setDeck)
      .meta(PhMeta::OptionsMethod, "deckOptions")
      .meta(PhMeta::Description,
            "Which one, by its serial number. Empty is the first that is "
            "plugged in.")
      .property("brightness", &R::brightness, &R::setBrightness)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Max, 1.0)
      .property("showsPresses", &R::showsPresses, &R::setShowsPresses)
      .meta(PhMeta::Description, "A frame around a key while it is held.")
      .property("font", &R::font, &R::setFont)
      .meta(PhMeta::Description, "Of the texts; one of the system's if none.")
      .property("keys", &R::keys, &R::setKeys)
      .meta(PhMeta::Widget, "records")
      .meta(PhMeta::Description,
            "What is on the keys and the strip while no graph puts something "
            "else there.")
      .readOnlyProperty("lastEvent", &R::lastEvent)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "What was pressed or turned last: which key is which.")
      .method("setKeyText", &R::setKeyText)
      .params({"key", "text"})
      .method("setKeyColor", &R::setKeyColor)
      .params({"key", "color"})
      .method("clearKey", &R::clearKey)
      .params({"key"})
      .method("isHeld", &R::isHeld)
      .params({"key"})
      .meta(PhMeta::ReadOnly);
}
