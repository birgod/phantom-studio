#include "scene/composite/components/PhLottieLayerComponent.hpp"

#include "animation/PhLottie.hpp"
#include "animation/PhLottieMachineRun.hpp"
#include "animation/PhLottiePlayback.hpp"
#include "asset/PhAssetServer.hpp"
#include "core/PhGradient.hpp"
#include "core/PhLease.hpp"
#include "core/PhLog.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "math/PhTween.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "render/PhVectorCanvas2d.hpp"
#include "resource/texture/PhTextureResource.hpp"
#include "resource/vector/PhLottieResource.hpp"
#include "scene/PhComponentRules.hpp"
#include "scene/PhControlBoard.hpp"
#include "scene/PhPointerRouting.hpp"
#include "scene/PhScene.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhLayerVectorPicture.hpp"
#include "scene/composite/PhSceneComposite.hpp"

#include <algorithm>
#include <cmath>
#include <exception>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace {

using Members = std::map<std::string, PhVariant>;
using Machine = PhLottieMachine;
using MachineRun = PhLottieMachineRun;
using File = PhLottieResource::File;

PhVariant membersOf(const PhVariant &given) {
  const auto members = given.getAs<Members>();
  return PhVariant(std::make_shared<Members>(members ? *members : Members()));
}

// Of values, one is only kept as plain data is.
PhVariant plainMembersOf(const PhVariant &given) {
  PhVariant all = membersOf(given);
  for (auto &[name, value] : *all.getAs<Members>())
    if (const auto gradient = value.getAs<PhGradient>())
      value = gradient->toPlain();
  return all;
}

PhLottie::Fit fitOf(const PhVariant &fits, const std::string &name) {
  const auto members = fits.getAs<Members>();
  const auto at = members->find(name);
  const std::string how = at != members->end() && at->second.isString()
                              ? at->second.toString()
                              : std::string();
  return how == "Fill"      ? PhLottie::Fit::Fill
         : how == "Stretch" ? PhLottie::Fit::Stretch
                            : PhLottie::Fit::Fit;
}

// None if there is no such texture, or it does not come up.
PhLease<PhTextureResource> textureOf(const std::string &id) {
  std::string error;
  const PhVariant found = PhAssetServer::resolveReference(
      id, PhTypeRegistry::getType<PhTextureResource>(), &error);
  auto texture = found.getAs<PhTextureResource>();
  try {
    if (texture && texture.use_count() > 0)
      return PhLease(std::move(texture));
  } catch (const std::exception &e) {
    error = e.what();
  }
  PH_LOG_WARN("Lottie: a picture is left as it is: {}",
              error.empty() ? id + " cannot be used" : error);
  return {};
}

PhVariant variantOf(const Machine::Value &value) {
  if (const auto *number = std::get_if<double>(&value))
    return PhVariant(*number);
  if (const auto *flag = std::get_if<bool>(&value))
    return PhVariant(*flag);
  if (const auto *text = std::get_if<std::string>(&value))
    return PhVariant(*text);
  return {};
}

// As one of the kind the input is. Nothing if it cannot be.
Machine::Value valueOf(const PhVariant &from, const Machine::Value &like) {
  const bool isNumber = from.isNumeric() || from.isBool();
  if (std::holds_alternative<double>(like) && isNumber)
    return from.toDouble();
  if (std::holds_alternative<bool>(like) && isNumber)
    return from.toDouble() != 0.0;
  if (std::holds_alternative<std::string>(like) && from.isString())
    return from.toString();
  return {};
}

std::optional<PhLottiePlayback::Part> partOf(const File *file,
                                             const std::string &marker) {
  if (file && !marker.empty())
    for (const PhLottie::Marker &each : file->markers())
      if (each.name == marker)
        return PhLottiePlayback::Part{each.start, each.duration};
  return std::nullopt;
}

} // namespace

struct PhLottieLayerComponent::Impl final : MachineRun::Stage {
  PhRef<PhLottieResource> animation;
  // What is played of it, held so that another is told from it.
  std::shared_ptr<const File> file;
  PhLottiePlayback playback;
  // As they are set. What is played is another matter while a machine runs.
  std::string clip, theme, marker, stateMachine;
  bool loop = true;
  double rate = 1.0;
  PhArchive themed; // what the theme makes of the file
  // Their values are never changed in place: whoever read them holds the same.
  PhVariant values{std::make_shared<Members>()};
  PhVariant inputs{std::make_shared<Members>()};
  PhVariant fits{std::make_shared<Members>()};
  bool themeIsNew = false, valuesAreNew = false; // to the animation
  // The textures shown in place of the file's pictures, by the slots' names.
  struct Picture {
    std::string id;
    PhLease<PhTextureResource> use; // while the layer is shown
    std::shared_ptr<const PhImage> image;
    bool isLookedFor = false; // whether there is one or not
    bool isComing = false;    // is still being read
  };
  std::map<std::string, Picture> pictures;
  bool picturesAreNew = false; // there may be others by now
  bool playOnStart = true;
  std::optional<double> lastMoment; // PhScene::contentTime

  // What is there only while a machine runs.
  struct Led {
    std::shared_ptr<const Machine> machine;
    std::unique_ptr<MachineRun> run;
    std::optional<std::string> clip, theme;
    PhColor background{0.0f, 0.0f, 0.0f, 0.0f};
    // Going back to one it had costs nothing.
    std::map<std::shared_ptr<const File>, std::shared_ptr<PhLottie>> opened;
    struct Blend {
      PhLottie::Moment moment;
      Machine::Transition by;
      double gone = 0.0;
    };
    std::optional<Blend> blend;
    std::shared_ptr<PhControlState> control =
        std::make_shared<PhControlState>();
    std::set<int> held; // the pointers that press it
    bool isHeld = false;
    bool isProblemTold = false;
  };
  std::unique_ptr<Led> led;
  bool isWanted = false; // to run one, if there is one
  // Told when it is done with what it is at.
  std::vector<std::string> events;
  std::string customEvent;
  std::string stateTold;
  bool fileIsNew = false;

  PhLayerVectorPicture picture;
  struct Drawn {
    PhLottie::Moment moment;
    PhColor background{0.0f, 0.0f, 0.0f, 0.0f};
    PhLayerVectorPicture::Pixels pixels;
    bool operator==(const Drawn &) const = default;
  };
  std::optional<Drawn> drawn; // what the picture shows

  // The one that is chosen, as far as it is there yet.
  std::shared_ptr<const File> chosen() const {
    return animation ? animation->file(clip) : nullptr;
  }
  std::shared_ptr<const Machine> chosenMachine() const {
    return animation ? animation->machine(stateMachine) : nullptr;
  }
  // One being read again keeps what there was until it is there.
  bool isComing() const {
    return animation && !animation->file() &&
           animation->loadStatus() == PhResourceStatus::Loading;
  }

  PhLottiePlayback::Course course() const {
    return {partOf(file.get(), marker), rate, loop, 0, false, false};
  }
  PhLottiePlayback::Course courseOf(const Machine::State &state) const {
    return {partOf(file.get(), state.marker),
            state.isBackwards ? -state.speed : state.speed,
            state.isLooping,
            state.rounds,
            state.isBouncing,
            state.isPlaying};
  }

  // The file that is to be shown now. True if it is another one.
  bool takeFile() {
    auto wanted =
        led && led->clip && animation ? animation->file(*led->clip) : chosen();
    if (wanted == file || isComing())
      return false;
    file = std::move(wanted);
    std::shared_ptr<PhLottie> lottie;
    if (file && led) {
      auto &opened = led->opened[file];
      lottie = opened = opened ? opened : file->open();
    } else if (file) {
      lottie = file->open();
    }
    playback.setAnimation(std::move(lottie));
    if (!led)
      playback.setPart(partOf(file.get(), marker));
    themeIsNew = true;
    fileIsNew = true;
    picturesAreNew = true;
    drawn.reset();
    return true;
  }

  // The id of the texture that is set there.
  std::string pictureAt(const std::string &name) const {
    const auto given = values.getAs<Members>();
    const auto value = given->find(name);
    return value != given->end() && value->second.isString()
               ? value->second.toString()
               : std::string();
  }
  void findPictures() {
    std::map<std::string, Picture> next;
    if (file)
      for (const std::string &name : file->openPictures()) {
        const std::string id = pictureAt(name);
        if (id.empty())
          continue;
        Picture &one = next[name];
        if (const auto at = pictures.find(name);
            at != pictures.end() && at->second.id == id)
          one = std::move(at->second);
        one.id = id;
        if (!std::exchange(one.isLookedFor, true))
          one.use = textureOf(id);
      }
    pictures = std::move(next);
    valuesAreNew = true;
  }
  // What they show by now. One that is being read leaves what there was.
  void followPictures() {
    if (std::exchange(picturesAreNew, false))
      findPictures();
    for (auto &[name, one] : pictures) {
      if (!one.use)
        continue;
      one.isComing = one.use->loadStatus() == PhResourceStatus::Loading;
      one.use->update();
      auto image = one.use->acquireImage();
      if (image == one.image || (!image && one.isComing))
        continue;
      one.image = std::move(image);
      valuesAreNew = true;
    }
  }
  bool picturesMove() const {
    return std::ranges::any_of(pictures, [](const auto &each) {
      const Picture &one = each.second;
      return one.use && (one.isComing || one.use->isLive());
    });
  }

  // The animation, with the values it is to have by now.
  PhLottie *current() {
    PhLottie *lottie = playback.animation();
    if (std::exchange(themeIsNew, false)) {
      const bool isLed = led && led->theme && !led->theme->empty();
      themed = file ? file->themed(isLed ? *led->theme : theme) : PhArchive();
      valuesAreNew = true;
    }
    if (lottie && std::exchange(valuesAreNew, false)) {
      PhLottie::Pictures shown;
      for (const auto &[name, one] : pictures)
        shown[name] = {one.image, fitOf(fits, name)};
      if (lottie->setValues(*values.getAs<Members>(), themed, shown))
        drawn.reset();
    }
    return lottie;
  }

  PhLottie::Moment moment() const {
    if (!led || !led->blend)
      return playback.frame();
    const auto &[moment, by, gone] = *led->blend;
    return {moment.frame, moment.to,
            static_cast<float>(
                PhTween::bezier(gone / by.seconds, by.leave, by.arrive))};
  }

  // The machine that is to run now runs, and no other one.
  void followMachine() {
    if (isWanted && isComing())
      return;
    auto wanted = isWanted ? chosenMachine() : nullptr;
    if (wanted == (led ? led->machine : nullptr))
      return;
    if (led) {
      led.reset();
      themeIsNew = true;
      takeFile();
      playback.take(course(), true);
      playback.stop();
      // Without one it goes on as it is set to.
      if (isWanted && !wanted)
        playback.play();
    }
    if (!wanted)
      return;
    led = std::make_unique<Led>();
    led->machine = std::move(wanted);
    // Until a state plays something its first picture is there.
    playback.take({.isPlaying = false}, true);
    std::map<std::string, Machine::Value> first;
    for (const auto &[name, value] : *inputs.getAs<Members>())
      if (const int at = led->machine->input(name); at >= 0)
        first[name] =
            valueOf(value, led->machine->inputs[static_cast<size_t>(at)].first);
    led->run = std::make_unique<MachineRun>(*led->machine, *this, first);
    led->control->begin(PhVariant(std::string()));
  }

  void advance(double seconds) {
    if (!led)
      return playback.advance(seconds);
    if (led->isHeld)
      return;
    if (led->blend) {
      led->blend->gone += seconds;
      if (led->blend->gone >= led->blend->by.seconds) {
        led->blend.reset();
        led->run->blended();
      }
      return;
    }
    playback.advance(seconds);
    if (const auto [rounds, isOver] = playback.takePlayed(); rounds || isOver)
      led->run->played(rounds, isOver);
  }

  // ── MachineRun::Stage ─────────────────────────────────────────────────────

  void show(const Machine::State &state, bool fromStart) override {
    led->blend.reset();
    if (!led->clip || isAnother(state.clip))
      led->clip = isAnother(state.clip) ? state.clip : clip;
    fromStart |= takeFile();
    playback.take(courseOf(state), fromStart);
    led->background = state.background;
  }
  bool blend(const Machine::State &state,
             const Machine::Transition &by) override {
    if (!file || isAnother(state.clip))
      return false;
    led->blend = Led::Blend{
        {playback.frame(), playback.firstFrame(courseOf(state)), 0.0f}, by};
    return true;
  }
  void setTheme(const std::string &id) override {
    led->theme = id;
    themeIsNew = true;
  }
  void setFrame(double frame) override { playback.seekFrame(frame); }
  void setProgress(double progress) override {
    playback.seek(std::clamp(progress, 0.0, 1.0) * playback.duration());
  }
  void tell(const std::string &event) override {
    constexpr size_t kMost = 64; // at once
    if (events.size() < kMost)
      events.push_back(event);
  }
  // Whether the file has a clip of that name, and it is not the one shown.
  bool isAnother(const std::string &named) const {
    if (named.empty() || (file && file->name() == named))
      return false;
    const auto other = animation ? animation->file(named) : nullptr;
    return other && other->name() == named;
  }
};

PhLottieLayerComponent::PhLottieLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhLottieLayerComponent::~PhLottieLayerComponent() = default;

PhRef<PhLottieResource> PhLottieLayerComponent::animation() const {
  return _impl->animation;
}
void PhLottieLayerComponent::setAnimation(PhRef<PhLottieResource> animation) {
  if (_impl->animation.shared() == animation.shared())
    return;
  _impl->animation = std::move(animation);
  notifyPropertyChanged("animation");
  // What there is to set comes from the file.
  tellOfFile();
}
void PhLottieLayerComponent::tellOfFile() {
  for (const char *property :
       {"parameters", "pictureFitParameters", "duration", "hasClips",
        "hasThemes", "hasStateMachines", "inputParameters"})
    notifyPropertyChanged(property);
}

// What changed while something was done is told after it: whoever hears of it
// may do something in turn.
void PhLottieLayerComponent::tellChanges() {
  if (std::exchange(_impl->fileIsNew, false)) {
    if (!_impl->file)
      _impl->picture.clear();
    // As long as nobody has chosen another.
    if (auto *node = layer(); node && _impl->file)
      node->setSizeIfUnauthored(_impl->file->size());
    tellOfFile();
  }
  if (auto now = state(); now != _impl->stateTold) {
    _impl->stateTold = std::move(now);
    notifyPropertyChanged("state");
  }
  for (std::string &event : std::exchange(_impl->events, {})) {
    if (_impl->led)
      _impl->led->control->setValue(PhVariant(event));
    _impl->customEvent = std::move(event);
    notifyPropertyChanged("customEvent");
  }
  if (_impl->led && !_impl->led->run->problem().empty() &&
      !std::exchange(_impl->led->isProblemTold, true))
    PH_LOG_WARN("Lottie: {}", _impl->led->run->problem());
}

const std::string &PhLottieLayerComponent::clip() const { return _impl->clip; }
void PhLottieLayerComponent::setClip(const std::string &clip) {
  if (_impl->clip == clip)
    return;
  _impl->clip = clip;
  if (!_impl->led)
    _impl->playback.restart();
  for (const char *property : {"clip", "parameters", "pictureFitParameters",
                               "duration", "position", "hasThemes"})
    notifyPropertyChanged(property);
}
std::string PhLottieLayerComponent::clipOptions() const {
  std::string options = "\tFirst";
  if (_impl->animation)
    for (const std::string &name : _impl->animation->animations())
      options += "\n" + name;
  return options;
}
bool PhLottieLayerComponent::hasClips() const {
  return _impl->animation && !_impl->animation->animations().empty();
}

const std::string &PhLottieLayerComponent::theme() const {
  return _impl->theme;
}
void PhLottieLayerComponent::setTheme(const std::string &theme) {
  if (_impl->theme == theme)
    return;
  _impl->theme = theme;
  _impl->themeIsNew = true;
  for (const char *property : {"theme", "parameters"})
    notifyPropertyChanged(property);
}
std::string PhLottieLayerComponent::themeOptions() const {
  const auto file = _impl->chosen();
  const auto meant = file ? file->theme({}) : nullptr;
  std::string options =
      meant ? "\tDefault (" + meant->name + ")" : std::string("\tNone");
  if (meant)
    options += std::string("\n") + PhLottieResource::kNone + "\tNone";
  if (file)
    for (const auto &each : file->themes())
      options += "\n" + each->id + "\t" + each->name;
  return options;
}
bool PhLottieLayerComponent::hasThemes() const {
  const auto file = _impl->chosen();
  return file && (!file->themes().empty() || file->theme({}));
}

const PhVariant &PhLottieLayerComponent::values() const {
  return _impl->values;
}
void PhLottieLayerComponent::setValues(const PhVariant &values) {
  _impl->values = plainMembersOf(values);
  _impl->valuesAreNew = true;
  _impl->picturesAreNew = true;
  notifyPropertyChanged("values");
  notifyPropertyChanged("pictureFitParameters");
}
void PhLottieLayerComponent::setValue(const std::string &name,
                                      const PhVariant &value) {
  Members members = *_impl->values.getAs<Members>();
  if (value.isValid() && !value.isNull())
    members[name] = value;
  else
    members.erase(name);
  setValues(PhVariant(std::make_shared<Members>(std::move(members))));
}

PhVariant PhLottieLayerComponent::parameters() const {
  if (const auto file = _impl->chosen())
    return file->parameters(_impl->theme);
  return PhVariant(std::make_shared<std::vector<PhVariant>>());
}

const PhVariant &PhLottieLayerComponent::pictureFits() const {
  return _impl->fits;
}
void PhLottieLayerComponent::setPictureFits(const PhVariant &fits) {
  _impl->fits = membersOf(fits);
  _impl->valuesAreNew = true;
  notifyPropertyChanged("pictureFits");
}
void PhLottieLayerComponent::setPictureFit(const std::string &name,
                                           const std::string &fit) {
  Members members = *_impl->fits.getAs<Members>();
  if (fit.empty())
    members.erase(name);
  else
    members[name] = fit;
  setPictureFits(PhVariant(std::make_shared<Members>(std::move(members))));
}
PhVariant PhLottieLayerComponent::pictureFitParameters() const {
  auto list = std::make_shared<std::vector<PhVariant>>();
  if (const auto file = _impl->chosen())
    for (const std::string &name : file->openPictures()) {
      if (_impl->pictureAt(name).empty())
        continue;
      auto item = std::make_shared<Members>();
      (*item)["name"] = name;
      (*item)["label"] = name + " Fit";
      (*item)["after"] = "values/" + name;
      (*item)["type"] = std::string("choice");
      (*item)["options"] = std::string("Fit\nFill\nStretch");
      (*item)["default"] = std::string("Fit");
      (*item)["description"] =
          std::string("How a picture of another shape is put where the file "
                      "has its own. Fit shows all of it, Fill covers the place "
                      "and cuts off what stands out, Stretch pulls it to the "
                      "same shape.");
      list->push_back(PhVariant(std::move(item)));
    }
  return PhVariant(std::move(list));
}

const std::string &PhLottieLayerComponent::marker() const {
  return _impl->marker;
}
void PhLottieLayerComponent::setMarker(const std::string &marker) {
  if (_impl->marker == marker)
    return;
  _impl->marker = marker;
  if (!_impl->led) {
    _impl->playback.setPart(partOf(_impl->file.get(), marker));
    _impl->playback.restart();
  }
  for (const char *property : {"marker", "duration", "position"})
    notifyPropertyChanged(property);
}
std::string PhLottieLayerComponent::markerOptions() const {
  std::string options = "\tAll";
  if (const auto file = _impl->chosen())
    for (const PhLottie::Marker &each : file->markers())
      options += "\n" + each.name;
  return options;
}

// ── State machine ───────────────────────────────────────────────────────────

const std::string &PhLottieLayerComponent::stateMachine() const {
  return _impl->stateMachine;
}
void PhLottieLayerComponent::setStateMachine(const std::string &machine) {
  if (_impl->stateMachine == machine)
    return;
  _impl->stateMachine = machine;
  for (const char *property : {"stateMachine", "inputParameters"})
    notifyPropertyChanged(property);
}
std::string PhLottieLayerComponent::stateMachineOptions() const {
  const auto meant = _impl->animation ? _impl->animation->machine() : nullptr;
  if (!meant)
    return "\tNone";
  std::string options =
      "\tDefault (" + meant->name + ")\n" + PhLottieResource::kNone + "\tNone";
  for (const auto &each : _impl->animation->machines())
    options += "\n" + each->id + "\t" + each->name;
  return options;
}
bool PhLottieLayerComponent::hasStateMachines() const {
  return _impl->animation && _impl->animation->machine();
}

const PhVariant &PhLottieLayerComponent::inputs() const {
  return _impl->inputs;
}
void PhLottieLayerComponent::setInputs(const PhVariant &inputs) {
  const auto before = _impl->inputs.getAs<Members>();
  _impl->inputs = membersOf(inputs);
  const auto now = _impl->inputs.getAs<Members>();
  notifyPropertyChanged("inputs");
  for (const auto &[name, value] : *now)
    if (const auto at = before->find(name);
        at == before->end() || !(at->second == value))
      setInput(name, value);
}
void PhLottieLayerComponent::setInput(const std::string &name,
                                      const PhVariant &value) {
  if (!_impl->led)
    return;
  MachineRun &run = *_impl->led->run;
  run.setInput(name, valueOf(value, run.input(name)));
  tellChanges();
}
void PhLottieLayerComponent::fireInput(const std::string &name) {
  if (!_impl->led)
    return;
  _impl->led->run->fire(name);
  tellChanges();
}
PhVariant PhLottieLayerComponent::input(const std::string &name) const {
  if (_impl->led)
    return variantOf(_impl->led->run->input(name));
  const auto machine = _impl->chosenMachine();
  const int at = machine ? machine->input(name) : -1;
  if (at < 0)
    return {};
  const Machine::Value &first = machine->inputs[static_cast<size_t>(at)].first;
  const auto given = _impl->inputs.getAs<Members>();
  if (const auto set = given->find(name); set != given->end())
    if (const auto value = valueOf(set->second, first); value.index() != 0)
      return variantOf(value);
  return variantOf(first);
}
PhVariant PhLottieLayerComponent::inputParameters() const {
  auto list = std::make_shared<std::vector<PhVariant>>();
  if (const auto machine = _impl->chosenMachine())
    for (const Machine::Input &input : machine->inputs) {
      if (input.isEvent())
        continue;
      auto item = std::make_shared<Members>();
      (*item)["name"] = input.name;
      (*item)["type"] =
          std::string(std::holds_alternative<double>(input.first) ? "float"
                      : std::holds_alternative<bool>(input.first) ? "bool"
                                                                  : "text");
      (*item)["description"] =
          std::string("An input of the state machine, as it begins.");
      (*item)["default"] = variantOf(input.first);
      list->push_back(PhVariant(std::move(item)));
    }
  return PhVariant(std::move(list));
}
std::string PhLottieLayerComponent::state() const {
  return _impl->led ? _impl->led->run->state().name : std::string();
}
const std::string &PhLottieLayerComponent::customEvent() const {
  return _impl->customEvent;
}

bool PhLottieLayerComponent::takesPointer() const {
  return _impl->led && _impl->led->machine->takesPointer;
}
bool PhLottieLayerComponent::takesHover() const {
  return _impl->led && _impl->led->machine->takesHover;
}
void PhLottieLayerComponent::onPointer(const PhLayerPointer &pointer) {
  using Phase = PhScenePointer::Phase;
  if (!_impl->led || _impl->led->isHeld)
    return;
  Impl::Led &led = *_impl->led;
  const PhVector2f part{pointer.at.x() / pointer.size.x(),
                        pointer.at.y() / pointer.size.y()};
  const auto isIn = [](float at) { return at >= 0.0f && at <= 1.0f; };
  std::optional<MachineRun::Layers> under;
  if (isIn(part.x()) && isIn(part.y()) && pointer.phase != Phase::Cancel) {
    under.emplace();
    if (PhLottie *lottie =
            led.machine->layers.empty() ? nullptr : _impl->current())
      under = lottie->layersAt(
          _impl->moment(),
          {part.x() * lottie->width(), part.y() * lottie->height()},
          led.machine->layers);
  }
  const auto *over = under ? &*under : nullptr;
  switch (pointer.phase) {
  case Phase::Move:
    led.run->move(pointer.pointer, over);
    break;
  case Phase::Press:
    if (led.held.insert(pointer.pointer).second && led.held.size() == 1)
      led.control->press();
    led.run->press(pointer.pointer, over);
    break;
  case Phase::Release:
  case Phase::Cancel:
    if (pointer.phase == Phase::Release)
      led.run->release(pointer.pointer, over);
    else
      led.run->leave(pointer.pointer);
    if (led.held.erase(pointer.pointer) > 0 && led.held.empty())
      led.control->release();
    break;
  case Phase::Scroll:
    return;
  }
  tellChanges();
}

// ── Playing ─────────────────────────────────────────────────────────────────

bool PhLottieLayerComponent::loop() const { return _impl->loop; }
void PhLottieLayerComponent::setLoop(bool loop) {
  if (_impl->loop == loop)
    return;
  _impl->loop = loop;
  if (!_impl->led)
    _impl->playback.setLoop(loop);
  notifyPropertyChanged("loop");
}

double PhLottieLayerComponent::playbackRate() const { return _impl->rate; }
void PhLottieLayerComponent::setPlaybackRate(double rate) {
  if (_impl->rate == rate || !std::isfinite(rate))
    return;
  _impl->rate = rate;
  if (!_impl->led)
    _impl->playback.setRate(rate);
  notifyPropertyChanged("playbackRate");
}

bool PhLottieLayerComponent::playOnStart() const { return _impl->playOnStart; }
void PhLottieLayerComponent::setPlayOnStart(bool playOnStart) {
  if (_impl->playOnStart == playOnStart)
    return;
  _impl->playOnStart = playOnStart;
  notifyPropertyChanged("playOnStart");
}

double PhLottieLayerComponent::position() const {
  return _impl->playback.position();
}
double PhLottieLayerComponent::duration() const {
  if (const double played = _impl->playback.duration(); played > 0.0)
    return played;
  const auto file = _impl->chosen();
  return file ? file->duration() : 0.0;
}

bool PhLottieLayerComponent::isPlaying() const {
  return _impl->led ? !_impl->led->isHeld : _impl->playback.isPlaying();
}
void PhLottieLayerComponent::setPlaying(bool playing) {
  playing ? play() : pause();
}
void PhLottieLayerComponent::play() {
  // A machine only runs with the scene.
  _impl->isWanted |= isStarted();
  if (_impl->led)
    _impl->led->isHeld = false;
  else
    _impl->playback.play();
  _impl->followMachine();
  notifyPropertyChanged("playing");
  tellChanges();
}
void PhLottieLayerComponent::pause() {
  if (_impl->led)
    _impl->led->isHeld = true;
  else
    _impl->playback.pause();
  notifyPropertyChanged("playing");
}
void PhLottieLayerComponent::stop() {
  _impl->isWanted = false;
  _impl->followMachine();
  _impl->playback.stop();
  notifyPropertyChanged("playing");
  notifyPropertyChanged("position");
  tellChanges();
}
void PhLottieLayerComponent::seek(double seconds) {
  _impl->playback.seek(seconds);
  notifyPropertyChanged("position");
}

void PhLottieLayerComponent::playMarker(const std::string &marker) {
  setMarker(marker);
  if (_impl->led)
    return;
  _impl->playback.restart();
  play();
  notifyPropertyChanged("position");
}

PhTransport *PhLottieLayerComponent::transport() { return &_impl->playback; }

PhTextureResource *PhLottieLayerComponent::providedTexture() const {
  return _impl->picture.resource();
}

PhRectf PhLottieLayerComponent::wholeRect() const {
  const PhGpuTexture *texture = _impl->picture.texture();
  if (!_impl->file || !texture)
    return {0.0f, 0.0f, 1.0f, 1.0f};
  const PhVector2f &size = _impl->file->size();
  return {0.0f, 0.0f, size.x() / static_cast<float>(texture->width()),
          size.y() / static_cast<float>(texture->height())};
}

PhVector2f PhLottieLayerComponent::preferredLayerSize() const {
  const auto file = _impl->chosen();
  return file ? file->size() : PhVector2f{0.0f, 0.0f};
}

bool PhLottieLayerComponent::hasLiveContent() const {
  if (_impl->picturesMove())
    return true;
  if (_impl->led && (_impl->led->isHeld || _impl->led->blend))
    return !_impl->led->isHeld;
  return _impl->playback.isLive();
}

void PhLottieLayerComponent::onUpdateContent() {
  _impl->followMachine();
  _impl->takeFile();
  _impl->followPictures();
  if (_impl->led)
    for (const std::string &each : {id(), layer() ? layer()->id() : id()})
      if (PhControlBoard::find(each) != _impl->led->control)
        PhControlBoard::post(each, _impl->led->control);
  tellChanges();
  const auto *node = layer();
  const PhScene *scene = node ? node->scene() : nullptr;
  if (!scene)
    return;
  const double now = scene->contentTime();
  // A scene that plays says itself how much time passed (onUpdate), and none
  // does while it is paused.
  if (_impl->lastMoment && !isStarted())
    _impl->advance(now - *_impl->lastMoment);
  _impl->lastMoment = now;
}

// Here rather than with the content: whatever scales the layer has done so by
// now, and one nobody draws costs nothing.
void PhLottieLayerComponent::renderOffscreen2d(PhGpuCommandBuffer &cb) {
  PhLottie *lottie = layer() ? _impl->current() : nullptr;
  if (!lottie)
    return;
  const Impl::Drawn now{_impl->moment(),
                        _impl->led ? _impl->led->background
                                   : PhColor(0.0f, 0.0f, 0.0f, 0.0f),
                        PhLayerVectorPicture::pixelsOf(*layer())};
  if (now.pixels.empty() || _impl->drawn == now)
    return;
  _impl->drawn.reset();
  if (_impl->picture.draw(cb, now.pixels, [&](PhVectorCanvas2d &canvas) {
        if (now.background.a > 0.0f)
          canvas.fill(PhVectorPath::rect(0.0f, 0.0f,
                                         static_cast<float>(canvas.width()),
                                         static_cast<float>(canvas.height())),
                      PhVectorCanvas2d::kIdentity, now.background);
        lottie->draw(now.moment, canvas);
      }))
    _impl->drawn = now;
}

// No time passes for it while it is not shown, and it uses no textures.
void PhLottieLayerComponent::onActiveInHierarchyChanged(bool active) {
  PhLayerComponent::onActiveInHierarchyChanged(active);
  _impl->lastMoment.reset();
  if (!active)
    for (auto &[name, one] : _impl->pictures) {
      one.use.reset();
      one.isLookedFor = false;
    }
  _impl->picturesAreNew = true;
}

void PhLottieLayerComponent::onRewind() {
  const PhPlaybackState was = _impl->playback.playbackState();
  if (was == PhPlaybackState::Stopped && !_impl->led)
    return;
  const bool plays = _impl->led || was == PhPlaybackState::Playing ||
                     was == PhPlaybackState::Ended;
  stop();
  if (plays)
    play();
}

void PhLottieLayerComponent::onUnload() {
  _impl->led.reset();
  _impl->playback.setAnimation(nullptr);
  _impl->file.reset();
  _impl->pictures.clear();
  _impl->drawn.reset();
  _impl->picture.release();
  PhLayerComponent::onUnload();
}

void PhLottieLayerComponent::onStart() {
  PhLayerComponent::onStart();
  _impl->playback.stop();
  if (_impl->playOnStart)
    play();
}

void PhLottieLayerComponent::onStop() {
  stop();
  PhLayerComponent::onStop();
}

void PhLottieLayerComponent::onUpdate(double deltaTime) {
  PhLayerComponent::onUpdate(deltaTime);
  _impl->advance(deltaTime);
  tellChanges();
}

PH_REGISTRATION {
  using Lottie = PhLottieLayerComponent;
  PhType<Lottie>("LottieLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Lottie")
      .typeMeta(PhMeta::PresetCategory, "Composite")
      .typeMeta(PhMeta::PresetCompanions, "RendererLayerComponent")
      .typeMeta(PhMeta::Label, "Lottie")
      .typeMeta(PhMeta::Description,
                "Plays an animation of shapes, sharp at any size.")
      .typeMeta(PhMeta::ExclusiveRoles,
                phExclusiveRoles(PhTextureProvider2d::Role))
      .property("animation", &Lottie::animation, &Lottie::setAnimation)
      .meta(PhMeta::Description, "A Lottie file.")
      .method("clipOptions", &Lottie::clipOptions)
      .property("clip", &Lottie::clip, &Lottie::setClip)
      .meta(PhMeta::OptionsMethod, "clipOptions")
      .meta(PhMeta::EditorVisibleWhen, "hasClips")
      .meta(PhMeta::Description,
            "Which of the animations in the file is played, by its name "
            "there; empty is the one the file shows first.")
      .readOnlyProperty("hasClips", &Lottie::hasClips)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "Whether the file has more than one.")
      .method("themeOptions", &Lottie::themeOptions)
      .property("theme", &Lottie::theme, &Lottie::setTheme)
      .meta(PhMeta::OptionsMethod, "themeOptions")
      .meta(PhMeta::EditorVisibleWhen, "hasThemes")
      .meta(PhMeta::Description,
            "Which of the file's themes it is shown in, by its id there; empty "
            "is the one it is meant to have, and \"(none)\" is without any. "
            "What Values has goes before it.")
      .readOnlyProperty("hasThemes", &Lottie::hasThemes)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "Whether the file has any.")
      .method("markerOptions", &Lottie::markerOptions)
      .property("marker", &Lottie::marker, &Lottie::setMarker)
      .meta(PhMeta::OptionsMethod, "markerOptions")
      .meta(PhMeta::Description,
            "Only the part of it that has this name in the file is played, "
            "round and round with Loop on. Position and Duration are then "
            "those of the part.")
      .property("values", &Lottie::values, &Lottie::setValues)
      .meta(PhMeta::Widget, "parameters")
      .meta(PhMeta::WidgetSource, "parameters")
      .meta(PhMeta::Description,
            "What the file leaves open (its slots), an object by the names it "
            "gives them: a number, a list of them for a point or a colour (as "
            "seen on screen, 0 to 1), a text, a gradient ({stops: [{position, "
            "color: {r, g, b, a}}]}), or the id of a texture for a picture. "
            "One left out is the theme's, or the file's own.")
      .readOnlyProperty("parameters", &Lottie::parameters)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The values the file leaves open: a list of {name, type, "
            "description, default}.")
      .property("pictureFits", &Lottie::pictureFits, &Lottie::setPictureFits)
      .meta(PhMeta::Label, "Picture Fits")
      .meta(PhMeta::Widget, "parameters")
      .meta(PhMeta::WidgetSource, "pictureFitParameters")
      .meta(
          PhMeta::Description,
          "How each picture in Values is put where the file has its own, an "
          "object by the same names: \"Fit\" shows all of it, \"Fill\" covers "
          "the place and cuts off what stands out, \"Stretch\" pulls it to "
          "the same shape. One left out is Fit.")
      .readOnlyProperty("pictureFitParameters", &Lottie::pictureFitParameters)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The pictures that are set: a list of {name, type, description, "
            "default, options}.")
      .method("stateMachineOptions", &Lottie::stateMachineOptions)
      .property("stateMachine", &Lottie::stateMachine, &Lottie::setStateMachine)
      .meta(PhMeta::Label, "State Machine")
      .meta(PhMeta::OptionsMethod, "stateMachineOptions")
      .meta(PhMeta::EditorVisibleWhen, "hasStateMachines")
      .meta(
          PhMeta::Description,
          "What the file does when it is pointed at, by its id there; empty "
          "is the one it is meant to have, and \"(none)\" is nothing. It runs "
          "while the scene plays, and then chooses the clip, the theme, the "
          "marker and how they are played.")
      .readOnlyProperty("hasStateMachines", &Lottie::hasStateMachines)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "Whether the file has any.")
      .property("inputs", &Lottie::inputs, &Lottie::setInputs)
      .meta(PhMeta::Widget, "parameters")
      .meta(PhMeta::WidgetSource, "inputParameters")
      .meta(PhMeta::EditorVisibleWhen, "hasStateMachines")
      .meta(PhMeta::Description,
            "What the state machine goes by, an object by the names the file "
            "gives them: a number, a bool or a text. One left out begins at "
            "what the file says. A change while it runs works it.")
      .readOnlyProperty("inputParameters", &Lottie::inputParameters)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "The inputs of the state machine: a list of {name, type, "
            "description, default}.")
      .readOnlyProperty("state", &Lottie::state)
      .meta(PhMeta::EditorVisibleWhen, "hasStateMachines")
      .meta(PhMeta::Transient)
      .meta(
          PhMeta::Description,
          "The name of the state the state machine is in; empty while it does "
          "not run.")
      .readOnlyProperty("customEvent", &Lottie::customEvent)
      .meta(PhMeta::Label, "Custom Event")
      .meta(PhMeta::EditorVisibleWhen, "hasStateMachines")
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "What the state machine told last. A graph's Control node hears of "
            "each, and of a press.")
      .property("playing", &Lottie::isPlaying, &Lottie::setPlaying)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Whether it goes on. Works while the scene is stopped, to try it "
            "out.")
      .property("position", &Lottie::position, &Lottie::seek)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.01)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Description,
            "Which moment is shown. While it does not play, a graph, a fader "
            "or a timeline can lead it.")
      .property("loop", &Lottie::loop, &Lottie::setLoop)
      .meta(PhMeta::Description,
            "Begins again at its end. Off, it stays on its last picture.")
      .property("playbackRate", &Lottie::playbackRate, &Lottie::setPlaybackRate)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How fast it goes: 0.5 is slow motion, below 0 is backwards.")
      .property("playOnStart", &Lottie::playOnStart, &Lottie::setPlayOnStart)
      .meta(PhMeta::Description, "Begins when the scene does.")
      .readOnlyProperty("duration", &Lottie::duration)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Unit, "s")
      .method("play", &Lottie::play)
      .meta(PhMeta::Description, "Begins, or goes on from a pause.")
      .method("pause", &Lottie::pause)
      .meta(PhMeta::Description, "Holds it where it is.")
      .method("stop", &Lottie::stop)
      .meta(PhMeta::Description, "Goes back to its first picture.")
      .method("seek", &Lottie::seek)
      .params({"seconds"})
      .meta(PhMeta::Description, "Shows it as it is that long after its start.")
      .method("playMarker", &Lottie::playMarker)
      .params({"marker"})
      .meta(PhMeta::Description,
            "Plays the part of that name from its start; no name is all of "
            "it.")
      .method("setValue", &Lottie::setValue)
      .params({"name", "value"})
      .meta(PhMeta::Description,
            "Set one value; no value is the file's own again.")
      .method("setPictureFit", &Lottie::setPictureFit)
      .params({"name", "fit"})
      .meta(PhMeta::Description,
            "Set how one picture is put: \"Fit\", \"Fill\" or \"Stretch\"; an "
            "empty text is Fit.")
      .method("setInput", &Lottie::setInput)
      .params({"name", "value"})
      .meta(PhMeta::Description,
            "Set one input of the state machine while it runs.")
      .method("fireInput", &Lottie::fireInput)
      .params({"name"})
      .meta(PhMeta::Description,
            "Fire one of the state machine's events while it runs.")
      .method("input", &Lottie::input)
      .params({"name"})
      .meta(PhMeta::Description,
            "What an input of the state machine is at now.");
}
