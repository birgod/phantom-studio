#pragma once

#include "core/PhRef.hpp"
#include "math/PhTween.hpp"
#include "reflection/PhApi.hpp"
#include "resource/device/PhDeviceResource.hpp"

#include <memory>
#include <string>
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
  // The tab it is on, by its name.
  std::string page;

  bool isButton() const { return kind == PhPanelControlKind::Button; }
  bool hasVariable() const { return !isButton(); }
  std::string variableOptions() const;

  bool operator==(const PhPanelControl &other) const;
};

// The controls an operator works a show with, as a page in a browser: on this
// machine, a tablet, a phone. A slider or a colour sets a variable of a
// Variables asset and shows what it is when something else sets it; a button
// goes to a Variables Preset, or starts what a graph does with it (Control
// Panel node). Any number of people may have it open.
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
