#pragma once

#include <resource/3d/PhPhysicsSettingsResource.hpp>

#include <map>
#include <string>

// One instance of a MuJoCo engine plugin: which plugin, and how it is
// configured. What it does follows from what it rides on -- a collider takes
// the plugin's signed distance field as its shape, a body its passive forces,
// an actuator its control law.
//
// Everything sharing one resource shares one instance, which is how the bodies
// and actuators one plugin drives find each other.
class PhMujocoPluginSettingsResource : public PhPhysicsSettingsResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMujocoPluginSettingsResource();
  ~PhMujocoPluginSettingsResource() override;

  PhMujocoPluginSettingsResource(const PhMujocoPluginSettingsResource &) =
      delete;
  PhMujocoPluginSettingsResource &
  operator=(const PhMujocoPluginSettingsResource &) = delete;

  // The plugin's registered name, such as "mujoco.sdf.torus".
  std::string getPlugin() const;
  void setPlugin(const std::string &plugin);

  // The plugin's own attributes, as MuJoCo reads them: strings.
  std::map<std::string, std::string> getConfig() const;
  void setConfig(const std::map<std::string, std::string> &config);

  // State variables an actuator plugin integrates for each actuator it drives.
  int getActivations() const;
  void setActivations(int count);
};
