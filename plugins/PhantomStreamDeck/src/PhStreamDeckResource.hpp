#pragma once

#include <core/PhColor.hpp>
#include <core/PhRef.hpp>
#include <resource/device/PhControlDeviceResource.hpp>
#include "PhStreamDeck.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class PhFontResource;
class PhImage;
class PhImageTextureResource;
class PhStreamDeckHid;

enum class PhStreamDeckPlace : uint8_t { Key, Strip };

// What is on a key or on a part of the strip when no graph says otherwise.
struct PhStreamDeckKey {
  PhStreamDeckPlace place = PhStreamDeckPlace::Key;
  // From 1; of the strip, the part above that dial, or 0 for all of it.
  int number = 1;
  std::string text;
  PhColor color = PhColor(0.0f, 0.0f, 0.0f);
  PhColor textColor = PhColor(1.0f, 1.0f, 1.0f);
  PhRef<PhImageTextureResource> image;

  bool operator==(const PhStreamDeckKey &other) const;
};

// What a graph or a script puts there instead; what is empty stays as it was.
struct PhStreamDeckShown {
  std::optional<std::string> text;
  std::optional<PhColor> color;
  std::shared_ptr<const PhImage> image;

  bool isEmpty() const { return !text && !color && !image; }
  bool operator==(const PhStreamDeckShown &other) const = default;
};

// An Elgato Stream Deck, plugged into this computer: its keys, dials and touch
// strip as a sensor ("StreamDeck", with a history, so that a quick press
// between two frames is not missed), and a text, a colour and a picture on each
// of its keys. Unplugged, it waits, and goes on when it is back.
//
// Its controls, as an expression names them (PhControlDeviceResource): key3 is
// 1 while it is held, dial1 goes from 0 to 1 in 50 clicks, press1 is 1 while
// that dial is held down.
class PhStreamDeckResource : public PhControlDeviceResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhStreamDeckResource();
  ~PhStreamDeckResource() override;

  // Which one, by its name and serial number; empty is the first there is.
  std::string deck() const;
  void setDeck(const std::string &name);
  // The ones plugged in, one a line (PhMeta::OptionsMethod).
  std::string deckOptions() const;
  float brightness() const; // 0 to 1
  void setBrightness(float brightness);
  // A frame around a key while it is held.
  bool showsPresses() const;
  void setShowsPresses(bool shows);
  // Of the texts; the system's when there is none.
  PhRef<PhFontResource> font() const;
  void setFont(PhRef<PhFontResource> font);
  std::vector<PhStreamDeckKey> keys() const;
  void setKeys(const std::vector<PhStreamDeckKey> &keys);

  // From any thread. The last to show something there is the one seen, until
  // it withdraws. An empty one withdraws from that place.
  void show(const void *owner, PhStreamDeckPlace place, int number,
            const PhStreamDeckShown &shown);
  void withdraw(const void *owner);

  // The same for scripts and agents.
  void setKeyText(int key, const std::string &text);
  void setKeyColor(int key, const PhColor &color);
  void clearKey(int key);
  bool isHeld(int key) const;

  // Of the strip of the deck that is open, or was last: one above each dial.
  int stripParts() const;

  // The last thing done to it, in words: which key is which.
  std::string lastEvent() const;

  bool hasControl(const std::string &name) const override;
  std::optional<double> controlValue(const std::string &name) const override;
  Moved lastMoved() const override;

  // Testing: decks other than the system's.
  void setHid(std::shared_ptr<PhStreamDeckHid> hid);

protected:
  std::unique_ptr<Driver> openDriver(std::string &why) override;
  void onEnable() override;

private:
  void readImages();
};
