#pragma once

#include "core/PhRef.hpp"
#include "math/PhTween.hpp"
#include "reflection/PhApi.hpp"
#include "resource/device/PhDeviceResource.hpp"

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class PhPanelListener;
class PhVariablesPresetResource;
class PhVariablesResource;

// What a control of a Control Panel looks like, and what it is for.
enum class PhPanelControlKind {
  // As the variable is: a slider for a number with a range, a pad for two
  // numbers, a colour for a colour.
  Auto,
  Slider,
  Field, // typed in
  Toggle,
  Choice, // one of `choices`
  Color,
  Pad,     // two numbers at once
  Display, // only shown
  // Pressed: goes to a preset if it has one, and a Control Panel node hears it.
  Button,
  // The states of a Scene Flow, to go to.
  Flow,
};

// The Scene Flows that play, as panels show and work them. An asset knows of
// none: what has them says how (scene/PhScenePanelFlows.cpp). From any thread.
class PH_API PhPanelFlows {
public:
  struct Now {
    std::vector<std::pair<std::string, std::string>> states; // id and name
    std::string on;       // the id of the one that is
    std::string next;     // of the one that is made ready
    double seconds = 0.0; // since it is on
    bool isHeld = false;  // the next waits to be taken
    bool isReady = false; // and can be
    bool isLed = false;   // another machine says where it goes
    std::string problem;
  };
  enum class Ask { GoTo, Prepare, Take, LetGo };

  virtual ~PhPanelFlows() = default;
  // As PhMeta::OptionsMethod has choices.
  virtual std::string options() = 0;
  // By the id of its asset; empty for the one that plays. Nothing while it does
  // not.
  virtual std::optional<Now> now(const std::string &flow) = 0;
  // False when that cannot be had.
  virtual bool ask(const std::string &flow, Ask what,
                   const std::string &stateId) = 0;
};

// One control of a Control Panel.
struct PH_API PhPanelControl {
  // What it says; the variable's name when empty.
  std::string name;
  PhPanelControlKind kind = PhPanelControlKind::Auto;
  // Where its variable is; the panel's own when none.
  PhRef<PhVariablesResource> variables;
  std::string variable;
  // One per line.
  std::string choices;
  PhRef<PhVariablesPresetResource> preset;
  double duration = 0.0; // seconds, to get to the preset
  PhTweenEasing easing = PhTweenEasing::SmoothStep;
  // The Scene Flow, by the id of its asset; empty for the one that plays.
  std::string flow;
  // The tab it is on, by its name.
  std::string page;

  bool isButton() const { return kind == PhPanelControlKind::Button; }
  bool isFlow() const { return kind == PhPanelControlKind::Flow; }
  bool hasVariable() const { return !isButton() && !isFlow(); }
  std::string flowOptions() const;
  std::string variableOptions() const;

  bool operator==(const PhPanelControl &other) const;
};

// The controls an operator works a show with, as a page in a browser: on this
// machine, a tablet, a phone. A slider or a colour sets a variable of a
// Variables asset and shows what it is when something else sets it; a button
// goes to a Variables Preset, or starts what a graph does with it (Control
// Panel node); the states of a Scene Flow are gone to, or made ready and taken.
// Any number of people may have it open.
//
// Nothing but what is on it can be set from there. With no password it listens
// only on this machine (127.0.0.1); reachable from others, it asks for the one
// `credential` names (HTTP Basic). It is served while something uses it: a
// graph with a Control Panel node that plays.
class PH_API PhControlPanelResource : public PhDeviceResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhControlPanelResource();
  ~PhControlPanelResource() override;

  std::string title() const;
  void setTitle(const std::string &title);
  // Those of the controls that say no other. With no controls at all there is
  // one for each of these.
  PhRef<PhVariablesResource> variables() const;
  void setVariables(PhRef<PhVariablesResource> variables);
  std::vector<PhPanelControl> controls() const;
  void setControls(const std::vector<PhPanelControl> &controls);

  std::string address() const;
  void setAddress(const std::string &address);
  int port() const;
  void setPort(int port);
  std::string path() const;
  void setPath(const std::string &path);
  std::string user() const;
  void setUser(const std::string &user);
  std::string credential() const;
  void setCredential(const std::string &credential);
  std::string tlsCertificate() const;
  void setTlsCertificate(const std::string &file);
  std::string tlsKey() const;
  void setTlsKey(const std::string &file);

  // Where to open it on this machine.
  std::string url() const;
  // How many have it open.
  int viewers() const;

  // The controls, and one more for each variable of `variables` that none of
  // them is for.
  std::vector<PhPanelControl> filled() const;
  void fill();
  // What its buttons are called, one per line, for a dropdown.
  std::string buttonOptions() const;

  // The buttons pressed from now on, while it is held. Any thread.
  std::unique_ptr<PhPanelListener> listen();

  // Once, as the engine starts.
  static void setFlows(PhPanelFlows *flows);

protected:
  std::unique_ptr<Driver> openDriver(std::string &why) override;
  std::chrono::milliseconds retryInterval() const override;
};

class PH_API PhPanelListener {
public:
  struct Inbox;
  explicit PhPanelListener(std::shared_ptr<PhControlPanelResource::Impl> impl);
  ~PhPanelListener();
  PhPanelListener(const PhPanelListener &) = delete;
  PhPanelListener &operator=(const PhPanelListener &) = delete;

  // What the buttons pressed since taken last are called, oldest first.
  std::vector<std::string> take();

private:
  std::shared_ptr<PhControlPanelResource::Impl> _impl;
  std::shared_ptr<Inbox> _inbox;
};
