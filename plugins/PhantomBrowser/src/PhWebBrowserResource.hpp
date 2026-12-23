#pragma once

#include <resource/device/PhDeviceResource.hpp>

#include <memory>
#include <string>

class PhMediaSource;

// A web page as an asset: a site, or an HTML file of the project, live. It is
// shown wherever a camera goes -- a Media Player, a texture -- and everything
// that shows it shows the same page, with one sound.
//
// Not to be taken for a Web Page (PhWebPageResource), which the engine serves
// for people to open elsewhere.
class PhWebBrowserResource : public PhDeviceResource {
public:
  PhWebBrowserResource();
  ~PhWebBrowserResource() override;

  std::string url() const;
  void setUrl(const std::string &url);
  int width() const;
  void setWidth(int width);
  int height() const;
  void setHeight(int height);
  float scale() const;
  void setScale(float scale);
  float maxRate() const;
  void setMaxRate(float perSecond);
  bool isTransparent() const;
  void setTransparent(bool transparent);

  float volume() const;
  void setVolume(float volume);
  bool isMuted() const;
  void setMuted(bool mute);
  std::string audioBus() const;
  void setAudioBus(const std::string &bus);

  // Loads it again, past whatever is kept of it.
  void reload();

  std::string title() const;
  // Where it is by now, which links and redirections may have changed.
  std::string address() const;
  bool isLoading() const;

  std::shared_ptr<PhMediaSource> openSource() const;

protected:
  void onEnable() override;
  void onDisable() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
