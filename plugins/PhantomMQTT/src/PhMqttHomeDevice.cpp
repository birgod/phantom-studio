#include "PhMqttHomeDevice.hpp"

#include <core/PhCharset.hpp>
#include <core/PhLog.hpp>
#include <core/PhString.hpp>
#include <graph/PhGraphValue.hpp>
#include <graph/PhNumericValue.hpp>
#include <resource/control/PhVariablesResource.hpp>
#include "PhMqttConnectionResource.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <set>
#include <stdexcept>
#include <string_view>

namespace {

using Members = std::map<std::string, PhVariant>;

// Variables that come and go, and renamed assets, which say nothing of it.
constexpr auto kLook = std::chrono::seconds(1);
// Home Assistant takes no state that is longer, in characters.
constexpr size_t kLongestState = 255;
// What a number without a range is offered with: it has to have one.
constexpr double kNoLimit = 1e12;
constexpr std::string_view kPlatforms[] = {"number", "switch", "text",
                                           "light",  "sensor", "binary_sensor"};

std::string baseOf(const std::string &device) { return "phantom/" + device; }

bool isIdLetter(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
         (c >= '0' && c <= '9') || c == '_' || c == '-';
}

// `name` as a part of an id, unlike that of any other name.
std::string partOf(const std::string &name) {
  std::string part;
  for (const char c : name)
    if (isIdLetter(c) && c != '-')
      part += c;
    else
      part += std::format("-{:02X}", static_cast<unsigned char>(c));
  return part;
}

// The first characters of a text that is too long.
std::string shortened(std::string text) {
  size_t characters = 0;
  size_t cut = 0;
  for (size_t i = 0; i < text.size(); ++i) {
    if ((static_cast<unsigned char>(text[i]) & 0xC0) == 0x80)
      continue;
    if (characters == kLongestState - 1)
      cut = i;
    if (++characters > kLongestState)
      return text.substr(0, cut) + "\u2026";
  }
  return text;
}

// A step of about a hundredth of the range, a power of ten; Home Assistant
// takes none below a thousandth.
double stepOf(double min, double max) {
  return std::max(std::pow(10.0, std::floor(std::log10((max - min) / 100.0))),
                  0.001);
}

int byteOf(double part) {
  return static_cast<int>(std::lround(std::clamp(part, 0.0, 1.0) * 255.0));
}

std::string wrapped(const PhVariant &value) {
  return PhArchive::object({{"value", PhArchive::fromVariant(value)}}).toJson();
}

} // namespace

// ── An entity ──────────────────────────────────────────────────────────────

std::string phMqttHomeId(const std::string &text) {
  std::string id = text;
  for (char &c : id)
    if (!isIdLetter(c))
      c = '_';
  return id;
}

bool PhMqttHomeEntity::isSet() const {
  return platform != "sensor" && platform != "binary_sensor";
}

PhArchive PhMqttHomeEntity::config(const std::string &device) const {
  const std::string topic = baseOf(device) + "/" + key;
  PhArchive about = PhArchive::object({{"platform", platform},
                                       {"unique_id", device + "_" + key},
                                       {"name", name},
                                       {"state_topic", topic}});
  if (isSet())
    about["command_topic"] = topic + "/set";
  if (platform == "light") {
    about["schema"] = "json";
    about["brightness"] = true;
    about["supported_color_modes"] = PhArchive::array({"rgb"});
    return about;
  }
  about["value_template"] = "{{ value_json.value }}";
  if (platform == "number") {
    const auto [min, max] = range.value_or(std::pair(-kNoLimit, kNoLimit));
    about["min"] = min;
    about["max"] = max;
    about["step"] = range ? stepOf(min, max) : 0.001;
    if (!range)
      about["mode"] = "box";
  } else if (platform == "sensor" && type == "number") {
    about["state_class"] = "measurement"; // for a curve of it
  }
  return about;
}

std::string PhMqttHomeEntity::state(std::array<double, 3> &lit) const {
  const PhVariant now = variables->value(variable);
  if (!now.isValid())
    return {};
  if (type == "bool")
    return wrapped(PhVariant(now.toBool() ? "ON" : "OFF"));
  if (type == "string")
    return wrapped(PhVariant(shortened(phValidUtf8(phValueText(now)))));
  const auto found = PhNumericValue::from(now);
  if (!found || !found->isFinite())
    return {};
  const auto &numbers = found->numbers;
  if (type == "number")
    return numbers.size() == 1 ? wrapped(PhVariant(numbers[0])) : "";
  if (type != "color") {
    std::string text;
    for (const double number : numbers)
      text += (text.empty() ? "" : ", ") + phValueText(PhVariant(number));
    return wrapped(PhVariant(text));
  }
  if (numbers.size() < 3)
    return {};
  if (platform != "light")
    return wrapped(
        PhVariant(std::format("#{:02X}{:02X}{:02X}", byteOf(numbers[0]),
                              byteOf(numbers[1]), byteOf(numbers[2]))));
  const double most = std::max({numbers[0], numbers[1], numbers[2]});
  if (byteOf(most) == 0)
    return PhArchive::object({{"state", "OFF"}}).toJson();
  if (!variables->isFading(variable))
    lit = {numbers[0], numbers[1], numbers[2]};
  return PhArchive::object(
             {{"state", "ON"},
              {"color_mode", "rgb"},
              {"brightness", byteOf(most)},
              {"color", PhArchive::object({{"r", byteOf(numbers[0] / most)},
                                           {"g", byteOf(numbers[1] / most)},
                                           {"b", byteOf(numbers[2] / most)}})}})
      .toJson();
}

void PhMqttHomeEntity::take(const std::string &payload,
                            const std::array<double, 3> &lit) const {
  if (platform == "text") {
    variables->setValue(variable, PhVariant(phValidUtf8(payload)));
    return;
  }
  if (platform == "switch") {
    if (payload != "ON" && payload != "OFF")
      throw std::invalid_argument("it is neither ON nor OFF");
    variables->setValue(variable, PhVariant(payload == "ON"));
    return;
  }
  if (platform == "number") {
    double number = 0.0;
    if (payload.empty() ||
        PhString::parseDouble(payload, number) != payload.size() ||
        !std::isfinite(number))
      throw std::invalid_argument("it is no number");
    variables->setValue(variable, PhVariant(number));
    return;
  }
  if (platform != "light")
    throw std::invalid_argument("it is not to be set");

  const PhArchive asked = PhArchive::fromJson(payload);
  const std::string state = asked.value("state", "");
  if (state != "ON" && state != "OFF")
    throw std::invalid_argument("it is neither ON nor OFF");
  const auto now = PhNumericValue::from(variables->value(variable));
  if (!now || now->count() < 3)
    throw std::invalid_argument("it is no colour now");
  // What the message leaves out stays, or is as it was before it went off.
  std::array<double, 3> color{now->numbers[0], now->numbers[1],
                              now->numbers[2]};
  if (byteOf(std::ranges::max(color)) == 0)
    color = lit;
  double brightness = std::ranges::max(color);
  if (const PhArchive *given = asked.find("color"); given && given->isObject())
    color = {given->value("r", 0.0) / 255.0, given->value("g", 0.0) / 255.0,
             given->value("b", 0.0) / 255.0};
  else if (brightness > 0.0)
    for (double &part : color)
      part /= brightness;
  if (const PhArchive *given = asked.find("brightness");
      given && given->isNumber())
    brightness = given->asDouble() / 255.0;
  if (state == "OFF")
    brightness = 0.0;
  auto wanted = std::make_shared<std::vector<PhVariant>>();
  for (const double part : color)
    wanted->emplace_back(part * brightness);
  wanted->emplace_back(now->count() > 3 ? now->numbers[3] : 1.0);
  variables->fadeTo(variable, PhVariant(std::move(wanted)),
                    std::clamp(asked.value("transition", 0.0), 0.0, 3600.0));
}

std::vector<PhMqttHomeEntity> phMqttHomeEntities(
    const std::vector<std::shared_ptr<PhVariablesResource>> &assets,
    bool writable) {
  std::vector<PhMqttHomeEntity> all;
  std::set<std::string> taken;
  for (const auto &asset : assets) {
    if (!asset)
      continue;
    const auto list = asset->parameters().getAs<std::vector<PhVariant>>();
    for (const PhVariant &each : list ? *list : std::vector<PhVariant>()) {
      const auto about = each.getAs<Members>();
      const auto name = about ? about->find("name") : Members::const_iterator();
      if (!about || name == about->end())
        continue;
      PhMqttHomeEntity entity;
      entity.variables = asset;
      entity.variable = name->second.toString();
      entity.type = asset->typeOf(entity.variable);
      const std::string &type = entity.type;
      if (type == "bool")
        entity.platform = writable ? "switch" : "binary_sensor";
      else if (type == "number")
        entity.platform = writable ? "number" : "sensor";
      else if (type == "string")
        entity.platform = writable ? "text" : "sensor";
      else if (type == "color")
        entity.platform = writable ? "light" : "sensor";
      else if (type == "vec2" || type == "vec3")
        entity.platform = "sensor";
      else
        continue;
      if (about->contains("min") && about->contains("max")) {
        const double min = about->at("min").toReal();
        const double max = about->at("max").toReal();
        if (min < max)
          entity.range = {min, max};
      }
      entity.name =
          phValidUtf8(assets.size() > 1 ? asset->name() + " " + entity.variable
                                        : entity.variable);
      // With its kind: Home Assistant does not make another of what it has.
      entity.key = std::format("{}_{}_{}", phMqttHomeId(asset->id()),
                               partOf(entity.variable), entity.platform);
      if (taken.insert(entity.key).second)
        all.push_back(std::move(entity));
    }
  }
  return all;
}

// ── The device ─────────────────────────────────────────────────────────────

PhMqttHomeDevice::PhMqttHomeDevice(
    std::shared_ptr<PhMqttConnectionResource> connection, Settings settings)
    : _connection(std::move(connection)), _settings(std::move(settings)),
      _base(baseOf(_settings.id)),
      _configTopic(
          std::format("{}/device/{}/config", _settings.prefix, _settings.id)),
      // Before anything is said: a subscription goes first, and brings what
      // was retained before it is replaced.
      _commands(_connection->listen(_base + "/+/set", 0)),
      _before(_connection->listen(_configTopic, 0)) {
  _connection->keepPresence(_base + "/connected");
}

PhMqttHomeDevice::~PhMqttHomeDevice() {
  if (_isOnline && _connection->connectionNumber() == _connected)
    send(_base + "/available", "offline");
}

bool PhMqttHomeDevice::send(const std::string &topic,
                            const std::string &payload) {
  return _connection->send({topic, payload, 0, true}).empty();
}

std::string PhMqttHomeDevice::error() const {
  if (const auto why = phMqttTopicError(_configTopic); !why.empty())
    return "discoveryPrefix: " + why;
  if (_entities.empty())
    return "There is no variable to show.";
  if (_settings.writable)
    return _connection->filterError(_base + "/+/set");
  return {};
}

PhArchive PhMqttHomeDevice::config() const {
  PhArchive availability =
      PhArchive::array({PhArchive::object({{"topic", _base + "/available"}})});
  // The one that tells when this program is gone without a word.
  if (const auto presence = _connection->keepPresence(_base + "/connected");
      !presence.topic.empty())
    availability.push(
        PhArchive::object({{"topic", presence.topic},
                           {"payload_available", presence.online},
                           {"payload_not_available", presence.offline}}));
  PhArchive components = PhArchive::object();
  for (const Told &each : _entities)
    components[each.entity.key] = each.entity.config(_settings.id);
  return PhArchive::object(
      {{"device",
        PhArchive::object({{"identifiers", PhArchive::array({_settings.id})},
                           {"name", _settings.title}})},
       {"origin", PhArchive::object({{"name", "PhantomStudio"}})},
       {"availability", std::move(availability)},
       {"availability_mode", "all"},
       {"components", std::move(components)}});
}

void PhMqttHomeDevice::look() {
  const auto now = Clock::now();
  if (now < _nextLook)
    return;
  _nextLook = now + kLook;
  std::vector<Told> next;
  for (auto &entity :
       phMqttHomeEntities(_settings.variables, _settings.writable)) {
    const auto was = std::ranges::find(
        _entities, entity.key, [](const Told &t) { return t.entity.key; });
    Told told = was == _entities.end() ? Told() : std::move(*was);
    told.entity = std::move(entity);
    next.push_back(std::move(told));
  }
  _entities = std::move(next);
}

void PhMqttHomeDevice::take() {
  for (const auto &message : _before->take()) {
    // From an earlier run, which may have had others. What another program of
    // the same id says now is not this one's to undo.
    if (!message->retain)
      continue;
    const PhArchive before = PhArchive::fromJson(message->payload);
    const PhArchive *components = before.find("components");
    if (!components || !components->isObject())
      continue;
    for (const auto &[key, about] : components->members()) {
      const std::string platform = about.value("platform", "");
      if (std::ranges::find(kPlatforms, platform) != std::end(kPlatforms) &&
          _known.try_emplace(key, platform).second)
        _described.clear();
    }
  }
  for (const auto &message : _commands->take()) {
    // One that was kept was meant for another time.
    if (message->retain || !_settings.writable)
      continue;
    const std::string &topic = message->topic;
    const std::string key =
        topic.substr(_base.size() + 1, topic.size() - _base.size() - 5);
    const auto told = std::ranges::find(
        _entities, key, [](const Told &t) { return t.entity.key; });
    if (told == _entities.end())
      continue;
    try {
      told->entity.take(message->payload, told->lit);
      told->nextAt = {}; // who asked waits for it
    } catch (const std::exception &e) {
      PH_LOG_WARN("Home Assistant Device: {} was not set to '{}': {}.",
                  told->entity.variable, phValidUtf8(message->payload),
                  e.what());
    }
  }
}

// Whether Home Assistant knows of all there is.
bool PhMqttHomeDevice::describe() {
  if (_entities.empty()) {
    // The last one went: the device with it.
    if (!_described.empty() && send(_configTopic, "")) {
      for (const auto &[key, platform] : _known)
        send(_base + "/" + key, "");
      _known.clear();
      _described.clear();
    }
    return false;
  }
  PhArchive now = config();
  const std::string text = now.toJson();
  if (text == _described)
    return true;
  std::map<std::string, std::string> gone = _known;
  for (const Told &each : _entities)
    gone.erase(each.entity.key);
  if (!gone.empty()) {
    // One is removed by being named with its kind alone, and then left out.
    for (const auto &[key, platform] : gone)
      now["components"][key] = PhArchive::object({{"platform", platform}});
    if (!send(_configTopic, now.toJson()))
      return false;
    for (const auto &[key, platform] : gone) {
      if (!send(_base + "/" + key, ""))
        return false;
      _known.erase(key);
    }
  }
  if (!send(_configTopic, text))
    return false;
  _described = text;
  for (const Told &each : _entities)
    _known[each.entity.key] = each.entity.platform;
  return true;
}

void PhMqttHomeDevice::tellValues() {
  const auto now = Clock::now();
  for (Told &each : _entities) {
    const PhMqttHomeEntity &entity = each.entity;
    // Asked for before the value is read: what comes after is for the next
    // time.
    const uint64_t changes = entity.variables->changesOf(entity.variable);
    if (!each.state.empty() && changes == each.changes && !each.isMoving)
      continue;
    if (now < each.nextAt)
      continue;
    const bool isMoving = entity.variables->isFading(entity.variable);
    const std::string state = entity.state(each.lit);
    if (!state.empty() && state != each.state) {
      if (!send(_base + "/" + entity.key, state))
        return;
      each.state = state;
      each.nextAt = now + _settings.interval;
    }
    each.changes = changes;
    each.isMoving = isMoving;
  }
}

void PhMqttHomeDevice::step() {
  look();
  const uint64_t connection = _connection->connectionNumber();
  if (connection != _connected) {
    // Told all of it again: this broker may know nothing.
    _connected = connection;
    _described.clear();
    _isOnline = false;
    for (Told &each : _entities) {
      each.state.clear();
      each.nextAt = {};
    }
  }
  take();
  // What an earlier run had is lost by describing this one, so not where the
  // answer to that may not come any more.
  if (connection == 0 || _connection->isReconnecting() || !describe())
    return;
  tellValues();
  if (!_isOnline)
    _isOnline = send(_base + "/available", "online");
}
