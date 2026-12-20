#include "PhMujocoPluginSettingsResource.hpp"

#include <reflection/PhReflection.hpp>

#include <algorithm>

struct PhMujocoPluginSettingsResource::Impl {
  std::string plugin;
  std::map<std::string, std::string> config;
  int activations = 0;
};

PhMujocoPluginSettingsResource::PhMujocoPluginSettingsResource()
    : _impl(std::make_unique<Impl>()) {}

PhMujocoPluginSettingsResource::~PhMujocoPluginSettingsResource() = default;

std::string PhMujocoPluginSettingsResource::plugin() const {
  return _impl->plugin;
}

void PhMujocoPluginSettingsResource::setPlugin(const std::string &plugin) {
  if (_impl->plugin == plugin)
    return;
  _impl->plugin = plugin;
  notifyPropertyChanged("plugin");
}

std::map<std::string, std::string>
PhMujocoPluginSettingsResource::config() const {
  return _impl->config;
}

void PhMujocoPluginSettingsResource::setConfig(
    const std::map<std::string, std::string> &config) {
  if (_impl->config == config)
    return;
  _impl->config = config;
  notifyPropertyChanged("config");
}

int PhMujocoPluginSettingsResource::activations() const {
  return _impl->activations;
}

void PhMujocoPluginSettingsResource::setActivations(int count) {
  count = std::max(count, 0);
  if (_impl->activations == count)
    return;
  _impl->activations = count;
  notifyPropertyChanged("activations");
}

PH_REGISTRATION {
  PhType<PhMujocoPluginSettingsResource>("MujocoPluginSettingsResource")
      .module("Mujoco")
      .type_meta(PhMeta::Category, "Physics")
      .constructor<>()
      .base_class<PhPhysicsSettingsResource>()
      .property("plugin", &PhMujocoPluginSettingsResource::plugin,
                &PhMujocoPluginSettingsResource::setPlugin)
      .property("config", &PhMujocoPluginSettingsResource::config,
                &PhMujocoPluginSettingsResource::setConfig)
      .property("activations", &PhMujocoPluginSettingsResource::activations,
                &PhMujocoPluginSettingsResource::setActivations);
}
