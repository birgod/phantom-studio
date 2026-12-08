#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// AMF0, the encoding of RTMP's commands and metadata: numbers, booleans,
// strings, objects and nulls -- what NetConnection/NetStream use.
struct PhAmf0 {
  enum class Type { Number, Boolean, String, Object, Null, Undefined, Array };

  Type type = Type::Null;
  double number = 0.0;
  bool boolean = false;
  std::string string;
  std::vector<std::pair<std::string, PhAmf0>>
      members;                  // Object / ECMA array (ordered)
  std::vector<PhAmf0> elements; // strict array

  static PhAmf0 num(double v) {
    PhAmf0 a;
    a.type = Type::Number;
    a.number = v;
    return a;
  }
  static PhAmf0 boolean_(bool v) {
    PhAmf0 a;
    a.type = Type::Boolean;
    a.boolean = v;
    return a;
  }
  static PhAmf0 str(std::string v) {
    PhAmf0 a;
    a.type = Type::String;
    a.string = std::move(v);
    return a;
  }
  static PhAmf0 null() { return PhAmf0{}; }
  static PhAmf0 undefined() {
    PhAmf0 a;
    a.type = Type::Undefined;
    return a;
  }
  static PhAmf0 object(std::vector<std::pair<std::string, PhAmf0>> m) {
    PhAmf0 a;
    a.type = Type::Object;
    a.members = std::move(m);
    return a;
  }

  // The member named `key` of an object, or null.
  const PhAmf0 *get(const std::string &key) const;

  void encode(std::vector<uint8_t> &out) const;
  // Decodes one value at `pos`, advancing it. False on malformed data.
  static bool decode(const uint8_t *data, size_t size, size_t &pos,
                     PhAmf0 &out);
  // Every value in a message body (a command: name, transaction, args...).
  static std::vector<PhAmf0> decodeAll(const uint8_t *data, size_t size);
};
