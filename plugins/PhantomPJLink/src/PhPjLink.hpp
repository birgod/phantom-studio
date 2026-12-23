#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// PJLink, as JBMIA's "PJLink Specifications" 2.10 give it: lines of text over
// TCP 4352, each ended by a carriage return.
//
//   %1POWR 1      the command POWR of class 1, told 1
//   %1POWR=OK     its answer, or ERR1 to ERR4
//   %1POWR ?      asked instead of told
//
// The projector speaks first: "PJLINK 0" lets anyone in, "PJLINK 1 498e4a67"
// wants a digest of that number and the password before the first command.
namespace PhPjLink {

constexpr int kPort = 4352;

// Without the carriage return.
std::string command(int cls, std::string_view name, std::string_view value);

struct Answer {
  std::string name; // "POWR"
  std::string value;
  // 1 to 4 of an ERR, or 0.
  int error() const;
};
// Nothing when the line is none.
std::optional<Answer> answer(std::string_view line);

struct Greeting {
  enum class Kind {
    Open,     // no password
    Password, // a digest by MD5, or by SHA-256 if it knows that
    Sha256,   // it does: the answer to kAskSha256
    Refused,  // the password was wrong
  } kind = Kind::Open;
  std::string random; // as hexadecimal
};
std::optional<Greeting> greeting(std::string_view line);
// Asks one with a password whether it knows SHA-256 (since 2.10). An older one
// answers otherwise, or not at all, and has to be connected to again.
inline constexpr const char *kAskSha256 = "PJLINK 2";

// What goes before the first command. Of the newer one, `own` is 32 hexadecimal
// digits of this side's choosing.
std::string digestMd5(std::string_view random, std::string_view password);
std::string digestSha256(std::string_view random, std::string_view own,
                         std::string_view password);
std::string md5(std::string_view data); // as hexadecimal

// "31" is "Digital 1". Empty when it is no input's code.
std::string inputName(std::string_view code);

} // namespace PhPjLink

enum class PhPjLinkPower : uint8_t {
  Unknown, // not heard from
  Off,
  On,
  Cooling,
  WarmingUp,
};

// How a projector is, as far as it has said.
struct PhPjLinkState {
  struct Input {
    std::string code; // "31"
    std::string name; // the projector's own, or empty
    bool operator==(const Input &) const = default;
  };
  struct Lamp {
    int hours = 0;
    bool on = false;
    bool operator==(const Lamp &) const = default;
  };

  bool isOnline = false;
  PhPjLinkPower power = PhPjLinkPower::Unknown;
  std::string input; // the code of the one shown
  std::vector<Input> inputs;
  std::optional<bool> videoMute;
  std::optional<bool> audioMute;
  std::optional<bool> freeze;
  std::vector<Lamp> lamps;
  // Six digits: fan, lamp, temperature, cover, filter, other; 0 is well, 1 a
  // warning, 2 an error.
  std::string complaints;
  std::string name;
  std::string maker;
  std::string model;

  bool operator==(const PhPjLinkState &) const = default;

  // What an input is called: the projector's name for it, or its kind and
  // number; with its code where two would be alike.
  std::string labelOf(const std::string &code) const;
  // The code of the input called `text`, whichever way that is said. Empty
  // when there is none.
  std::string codeOf(const std::string &text) const;
  // "Lamp error, filter warning", and whether any is an error. Empty when it
  // has nothing to complain of.
  std::string complaint(bool *isError = nullptr) const;
};
