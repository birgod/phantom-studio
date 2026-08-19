#include "PhWindowOutputResource.hpp"
#include "PhCompositeWindow.hpp"
#include "PhDisplay.hpp"
#include "PhReflection.hpp"

namespace {

// The entry that means "wherever this machine puts things by default". A name
// rather than a blank row, because a dropdown with an empty first line reads as
// a missing value rather than as an answer.
constexpr const char *kPrimaryScreen = "Primary display";

} // namespace

PhWindowOutputResource::PhWindowOutputResource() = default;
PhWindowOutputResource::~PhWindowOutputResource() = default;

std::unique_ptr<PhOutputTarget>
PhWindowOutputResource::createTarget(const PhOutputBinding &binding) {
  (void)binding; // a screen is chosen by the show, not by the machine
  // The window is named after the asset: an operator looking at a taskbar
  // needs the name the show calls this screen.
  return std::make_unique<PhCompositeWindow>(getName(), occupiedDisplay(),
                                             _fullscreen, _windowSize.x(),
                                             _windowSize.y());
}

uint32_t PhWindowOutputResource::occupiedDisplay() const {
  if (_screen.empty() || _screen == kPrimaryScreen)
    return 0;
  for (const PhDisplayInfo &display : PhDisplay::list())
    if (display.name == _screen)
      return display.id;
  // Named a screen nothing answers to. The primary display is the honest
  // answer -- this is a project opened at another venue, and re-patching is
  // where it goes from here.
  return 0;
}

void PhWindowOutputResource::setScreen(const std::string &screen) {
  const std::string wanted =
      (screen.empty() || screen == kPrimaryScreen) ? kPrimaryScreen : screen;
  if (_screen == wanted)
    return;
  _screen = wanted;
  // The live window was opened on another screen, so it has to be opened again.
  invalidateTarget();
}

const std::string &PhWindowOutputResource::getScreen() const {
  static const std::string primary = kPrimaryScreen;
  return _screen.empty() ? primary : _screen;
}

std::string PhWindowOutputResource::getScreenOptions() const {
  std::string options = kPrimaryScreen;
  bool sawCurrent = false;
  const std::string &current = getScreen();
  for (const PhDisplayInfo &display : PhDisplay::list()) {
    options += "\n" + display.name;
    if (display.name == current)
      sawCurrent = true;
  }
  // Named a screen that is not attached: keep it in the list so the panel says
  // where this is meant to go, instead of quietly reading as "primary".
  if (!sawCurrent && current != kPrimaryScreen)
    options += "\n" + current;
  return options;
}

void PhWindowOutputResource::setFullscreen(bool fullscreen) {
  if (_fullscreen == fullscreen)
    return;
  _fullscreen = fullscreen;
  invalidateTarget();
}

bool PhWindowOutputResource::getFullscreen() const { return _fullscreen; }

void PhWindowOutputResource::setWindowSize(const PhVector2i &size) {
  if (_windowSize == size || size.x() <= 0 || size.y() <= 0)
    return;
  _windowSize = size;
  invalidateTarget();
}

PH_REGISTRATION {
  PhType<PhWindowOutputResource>("WindowOutputResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhOutputResource>()
      .type_meta(PhMeta::AssetIcon, "window")
      .type_meta(PhMeta::Description, "A screen the show puts a picture on.")
      .property("screen", &PhWindowOutputResource::getScreen,
                &PhWindowOutputResource::setScreen)
      .meta("options_method", "getScreenOptions")
      .meta(PhMeta::Description,
            "Which screen this plays on, by name. Resolved when the window "
            "opens, so a screen that is not attached falls back to the "
            "primary one.")
      .property("fullscreen", &PhWindowOutputResource::getFullscreen,
                &PhWindowOutputResource::setFullscreen)
      .meta(PhMeta::Description, "Whether it takes that screen over.")
      .property("windowSize", &PhWindowOutputResource::getWindowSize,
                &PhWindowOutputResource::setWindowSize)
      .meta(PhMeta::Description,
            "How large the window is when it is not fullscreen. Not the "
            "surface resolution, which is the output node's size.")
      .method("getScreenOptions", &PhWindowOutputResource::getScreenOptions);
}
