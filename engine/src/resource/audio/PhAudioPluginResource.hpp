#pragma once

#include "core/PhDiagnostic.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "resource/PhResource.hpp"

#include <memory>
#include <string>

class PhAudioPluginInstance;

/**
 * @brief An instrument or an effect made for other programs, as an asset
 *
 * A VST3, CLAP or Audio Unit plugin with everything it is set to. An Audio
 * Plugin node of a signal graph plays it. It is open for as long as the asset
 * is loaded, so an edit of the graph does not interrupt it.
 */
class PH_API PhAudioPluginResource
    : public PhResource,
      public std::enable_shared_from_this<PhAudioPluginResource> {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAudioPluginResource();
  ~PhAudioPluginResource() override;

  // Which: "CLAP:com.maker.synth" (PhAudioPluginInfo::key()).
  std::string plugin() const;
  void setPlugin(const std::string &plugin);
  std::string pluginOptions() const;

  // What the plugin itself saves, as Base64.
  std::string state() const;
  void setState(const std::string &state);

  // What its knobs are at now, by their names. Setting it turns those it has.
  PhVariant values() const;
  void setValues(const PhVariant &values);
  // The knobs: a list of {name, type, description, default, min, max}.
  PhVariant parameters() const;
  std::string parameterOptions() const;

  // One knob. 0, and nothing, for a name there is none of.
  double parameter(const std::string &name) const;
  void setParameter(const std::string &name, double value);
  // As the plugin writes it: "440 Hz".
  std::string parameterText(const std::string &name) const;

  // The plugin's own window.
  void openWindow();
  void closeWindow();
  bool isWindowOpen() const;
  // Looks for plugins again, also into those that failed.
  void findPlugins();
  void openAgain();

  // How much later than it goes in the sound comes out.
  double latency() const;
  PhDiagnostic status() const;

  // Null while there is none.
  std::shared_ptr<PhAudioPluginInstance> instance() const;

protected:
  void onLoad() override;
  void onUnload() override;
  void onReload() override {}

private:
  void renew();
  void openHere();
  void listen();
  void report();
};
