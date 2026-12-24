#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

// What a HID device sends, by the names its own description gives it: a stick's
// x and y, a pedal's brake, button1. The description (its report descriptor)
// says where in a report each number is and what it is for; a device that has
// none is read byte by byte.
//
// A number that only says how far something has moved since the last report, a
// wheel or a dial, is added up, so that a reader who misses one has not lost
// it. Keys of a keyboard are left out: what is typed is nobody's business here.
class PH_API PhHidReport {
public:
  PhHidReport() = default;
  explicit PhHidReport(std::span<const uint8_t> descriptor);

  // Takes one report as it came, its number first where the device numbers
  // them. True when a value is another than before, or was never told.
  //
  // `scaled` makes numbers of a range that starts at 0 go from 0 to 1, those
  // of one below it from -1 to 1, and a hat its degrees, clockwise from up, or
  // -1 at rest; otherwise they are as the device has them.
  bool take(std::span<const uint8_t> report, bool scaled);

  // One for each; a button that is only told while it is held comes in when it
  // first is.
  const std::vector<std::string> &names() const { return _names; }
  const std::vector<double> &values() const { return _values; }

  // What a usage is called: "x", "volumeUp", or its numbers "u000c_0182".
  static std::string nameOf(uint16_t page, uint16_t usage);

private:
  struct Field {
    uint8_t report = 0;
    uint32_t bit = 0; // after the report's number
    uint32_t bits = 0;
    int64_t least = 0, most = 0;
    uint16_t page = 0;
    bool isRelative = false;
    // It holds the usages that are on, not the value of one.
    bool isList = false;
    size_t value = 0;   // of one that is no list
    uint16_t usage = 0; // likewise
    // Of a list, by what it holds.
    std::shared_ptr<const std::vector<uint16_t>> usages;
  };

  // What a list held once, and has a value since.
  struct List {
    std::string name;
    uint8_t report = 0;
    size_t value = 0;
  };

  size_t valueFor(const std::string &name);
  bool set(size_t value, double to);
  bool takeBytes(std::span<const uint8_t> report, bool scaled);
  bool takeLists(uint8_t number, std::span<const uint8_t> data);

  std::vector<Field> _fields;
  std::vector<List> _lists;
  bool _isNumbered = false;
  bool _hasKeys = false; // which are told in no way at all
  std::vector<std::string> _names;
  std::vector<double> _values;
  std::vector<char> _isTold; // by value
};
