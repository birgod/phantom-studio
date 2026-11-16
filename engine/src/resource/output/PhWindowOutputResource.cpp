#include "resource/output/PhWindowOutputResource.hpp"

#include "os/PhDisplay.hpp"
#include "output/PhCompositeWindow.hpp"
#include "reflection/PhReflection.hpp"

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
  const std::vector<PhDisplayInfo> displays = PhDisplay::list();
  const PhDisplayInfo *display =
      PhDisplay::find(displays, _screen, _screenPort);
  // Named a screen nothing answers to. The primary display is the honest
  // answer -- this is a project opened at another venue, and re-patching is
  // where it goes from here.
  return display ? display->id : 0;
}

void PhWindowOutputResource::assignScreen(const std::string &name,
                                          const std::string &port) {
  if (_screen == name && _screenPort == port)
    return;
  _screen = name;
  _screenPort = port;
  // The live window was opened on another screen, so it has to be opened again.
  invalidateTarget();
}

void PhWindowOutputResource::setScreen(const std::string &screen) {
  if (screen.empty() || screen == kPrimaryScreen) {
    assignScreen({}, {});
    return;
  }
  // The entry already chosen, chosen again: for a screen that is not attached
  // that is its bare name, and taking it as one would lose the port.
  if (screen == getScreen())
    return;
  for (const PhDisplayInfo &display : PhDisplay::list()) {
    if (display.label == screen) {
      assignScreen(display.name, display.port);
      return;
    }
  }
  assignScreen(screen, {});
}

std::string PhWindowOutputResource::getScreen() const {
  if (_screen.empty())
    return kPrimaryScreen;
  // Where it lands, said the way the list of screens says it.
  const std::vector<PhDisplayInfo> displays = PhDisplay::list();
  if (const PhDisplayInfo *display =
          PhDisplay::find(displays, _screen, _screenPort))
    return display->label;
  return _screen;
}

void PhWindowOutputResource::setScreenName(const std::string &name) {
  assignScreen(name == kPrimaryScreen ? std::string() : name, _screenPort);
}

void PhWindowOutputResource::setScreenPort(const std::string &port) {
  assignScreen(_screen, port);
}

std::string PhWindowOutputResource::getScreenOptions() const {
  std::string options = kPrimaryScreen;
  const std::string current = getScreen();
  bool sawCurrent = current == kPrimaryScreen;
  for (const PhDisplayInfo &display : PhDisplay::list()) {
    options += "\n" + display.label;
    if (display.label == current)
      sawCurrent = true;
  }
  // Named a screen that is not attached: keep it in the list so the panel says
  // where this is meant to go, instead of quietly reading as "primary".
  if (!sawCurrent)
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
      // Stored as screenName and screenPort; this is the choice over them.
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description,
            "Which screen this plays on. Kept as the screen's name and the "
            "connector it is on, so two screens of one model stay two. "
            "Resolved when the window opens, so a screen that is not attached "
            "falls back to the primary one.")
      .property("screenName", &PhWindowOutputResource::getScreenName,
                &PhWindowOutputResource::setScreenName)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "The name of the screen this plays on; empty for the primary "
            "display.")
      .property("screenPort", &PhWindowOutputResource::getScreenPort,
                &PhWindowOutputResource::setScreenPort)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Description,
            "The connector the screen was chosen on, which tells screens of "
            "one name apart.")
      .property("fullscreen", &PhWindowOutputResource::getFullscreen,
                &PhWindowOutputResource::setFullscreen)
      .meta(PhMeta::Description, "Whether it takes that screen over.")
      .property("windowSize", &PhWindowOutputResource::getWindowSize,
                &PhWindowOutputResource::setWindowSize)
      .meta(PhMeta::Description,
            "How large the window is when it is not fullscreen. The canvas "
            "is fitted into it and keeps its own resolution.")
      .method("getScreenOptions", &PhWindowOutputResource::getScreenOptions);
}
