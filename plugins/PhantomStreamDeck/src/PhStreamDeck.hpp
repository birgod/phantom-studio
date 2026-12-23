#pragma once

#include <core/PhByteArray.hpp>
#include <core/PhImage.hpp>
#include <device/sensor/PhSensors.hpp>
#include <math/PhVector.hpp>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

// What a Stream Deck says and is told, as HID reports. Written from Elgato's
// HID documentation (docs.elgato.com/streamdeck/hid); what that leaves out, of
// the first generation, the pedal and the byte that ends a picture on a Mini,
// is common knowledge of the free implementations.
//
// Keys, dials and parts of the strip are counted from 1, left to right and top
// to bottom, here and wherever a person sees them.

inline constexpr uint16_t kPhStreamDeckVendor = 0x0FD9;

// How a picture has to lie for the deck to show it upright.
enum class PhStreamDeckTurn : uint8_t {
  None,
  Half,
  Left,       // a quarter, against the clock
  Transposed, // columns for rows
};

// The reports it speaks.
enum class PhStreamDeckFamily : uint8_t { Original, Mini, Current };

struct PhStreamDeckModel {
  uint16_t product = 0;
  const char *name = "";
  PhStreamDeckFamily family = PhStreamDeckFamily::Current;
  PhStreamDeckTurn turn = PhStreamDeckTurn::Half;
  int columns = 0;
  int rows = 0;
  int keyWidth = 0; // 0: its keys show nothing
  int keyHeight = 0;
  // Keys after the others that only light up in a colour (a Neo's).
  int plainKeys = 0;
  int dials = 0;
  // The strip; 0 without one.
  int stripWidth = 0;
  int stripHeight = 0;

  int pictureKeys() const { return keyWidth > 0 ? columns * rows : 0; }
  int keys() const { return columns * rows + plainKeys; }
  // Of the strip: one above each dial, or all of it.
  int parts() const { return stripWidth > 0 ? (dials > 0 ? dials : 1) : 0; }

  // Null when it is no deck known here.
  static const PhStreamDeckModel *of(uint16_t product);
  static std::span<const PhStreamDeckModel> all();
};

// Something done to it.
struct PhStreamDeckEvent {
  enum class Kind : uint8_t {
    Key,
    DialPress,
    DialTurn,
    Tap,  // of the strip
    Hold, // a long one
    Swipe,
  };
  Kind kind = Kind::Key;
  int number = 0; // of the key or dial; 0 of the strip
  // 1 pressed, 0 let go; of a turn, how many clicks, clockwise above 0.
  int value = 0;
  // On the strip, 0 to 1 from its left and its top; `to` is where a swipe ends.
  PhVector2f at = PhVector2f(0.0f, 0.0f);
  PhVector2f to = PhVector2f(0.0f, 0.0f);

  bool operator==(const PhStreamDeckEvent &other) const = default;
};

// Makes events of the reports of one deck, which say how all its keys are.
class PhStreamDeckReader {
public:
  explicit PhStreamDeckReader(const PhStreamDeckModel &model);
  // With the report id first, as HIDAPI gives them.
  std::vector<PhStreamDeckEvent> read(std::span<const uint8_t> report);
  // Lets go of all that is held.
  std::vector<PhStreamDeckEvent> letGo();

private:
  void take(PhStreamDeckEvent::Kind kind, std::vector<bool> &was, size_t index,
            bool down, std::vector<PhStreamDeckEvent> &events);

  const PhStreamDeckModel &_model;
  std::vector<bool> _keys;
  std::vector<bool> _dials;
};

namespace PhStreamDeckReports {

// An upright RGB8 picture as the file the deck takes (a JPEG; the first
// generations a BMP). Empty when it cannot be made.
PhByteArray encode(const PhStreamDeckModel &model, const PhImage &picture);

// Output reports that put an encoded picture on a key, or on the whole strip.
std::vector<std::vector<uint8_t>> keyPicture(const PhStreamDeckModel &model,
                                             int key, const PhByteArray &file);
std::vector<std::vector<uint8_t>> stripPicture(const PhStreamDeckModel &model,
                                               const PhByteArray &file);

// Feature reports.
std::vector<uint8_t> brightness(const PhStreamDeckModel &model, int percent);
std::vector<uint8_t> plainKeyColor(int key, uint8_t r, uint8_t g, uint8_t b);
// What it shows when no program uses it.
std::vector<uint8_t> logo(const PhStreamDeckModel &model);

} // namespace PhStreamDeckReports

// An event as a deck's sensor publishes it, stamped as it arrived.
struct PhStreamDeckFrame {
  static constexpr const char *kKind = "StreamDeck";
  PhSensorStamp stamp;
  PhStreamDeckEvent event;
};
PhSensorFields phSensorFields(const PhStreamDeckFrame &frame);

using PhStreamDeckSensor = PhSensorOf<PhStreamDeckFrame>;
