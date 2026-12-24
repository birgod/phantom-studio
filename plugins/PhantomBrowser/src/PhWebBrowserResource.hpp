#pragma once

#include <resource/device/PhDeviceResource.hpp>
#include "PhBrowserPage.hpp"

#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

// Collects what a page says, for somebody on another thread.
class PhBrowserListener {
public:
  explicit PhBrowserListener(std::string name) : _name(std::move(name)) {}
  // Since the last call, oldest first.
  std::vector<PhBrowserMessage> take();
  void hear(const PhBrowserMessage &message);

private:
  const std::string _name;
  std::mutex _mutex;
  std::deque<PhBrowserMessage> _heard;
};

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
  // As the buttons of a browser do.
  void back();
  void forward();
  // To `url` again, wherever links have led.
  void home();

  std::string title() const;
  // Where it is by now, which links and redirections may have changed.
  std::string address() const;
  bool isLoading() const;

  std::shared_ptr<PhMediaSource> openSource() const;
  // The page while the asset is in use, or null. Any thread.
  std::shared_ptr<PhBrowserPage> page() const;
  // Hears what its pages say from here on; under one name, or empty for all.
  // For as long as it is held. Any thread.
  std::shared_ptr<PhBrowserListener> listen(const std::string &name) const;

protected:
  void onEnable() override;
  void onDisable() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
