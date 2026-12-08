#include "PhAmf0.hpp"

#include <cstring>

namespace {

void putString(std::vector<uint8_t> &out, const std::string &s) {
  out.push_back(static_cast<uint8_t>(s.size() >> 8));
  out.push_back(static_cast<uint8_t>(s.size()));
  out.insert(out.end(), s.begin(), s.end());
}

bool getString(const uint8_t *data, size_t size, size_t &pos, std::string &out,
               bool wide = false) {
  const size_t header = wide ? 4 : 2;
  if (pos + header > size)
    return false;
  size_t n = 0;
  for (size_t i = 0; i < header; ++i)
    n = (n << 8) | data[pos + i];
  pos += header;
  if (n > size - pos)
    return false;
  out.assign(reinterpret_cast<const char *>(data + pos), n);
  pos += n;
  return true;
}

bool getMembers(const uint8_t *data, size_t size, size_t &pos,
                std::vector<std::pair<std::string, PhAmf0>> &members) {
  for (int guard = 0; guard < 100000; ++guard) {
    std::string key;
    if (!getString(data, size, pos, key))
      return false;
    if (key.empty() && pos < size && data[pos] == 0x09) {
      ++pos; // object end marker
      return true;
    }
    PhAmf0 value;
    if (!PhAmf0::decode(data, size, pos, value))
      return false;
    members.emplace_back(std::move(key), std::move(value));
  }
  return false;
}

} // namespace

const PhAmf0 *PhAmf0::get(const std::string &key) const {
  for (const auto &[name, value] : members)
    if (name == key)
      return &value;
  return nullptr;
}

void PhAmf0::encode(std::vector<uint8_t> &out) const {
  switch (type) {
  case Type::Number: {
    out.push_back(0x00);
    uint64_t bits;
    std::memcpy(&bits, &number, 8);
    for (int i = 7; i >= 0; --i)
      out.push_back(static_cast<uint8_t>(bits >> (i * 8)));
    break;
  }
  case Type::Boolean:
    out.push_back(0x01);
    out.push_back(boolean ? 1 : 0);
    break;
  case Type::String:
    if (string.size() > 0xffff) {
      out.push_back(0x0c);
      for (int i = 3; i >= 0; --i)
        out.push_back(static_cast<uint8_t>(string.size() >> (i * 8)));
      out.insert(out.end(), string.begin(), string.end());
    } else {
      out.push_back(0x02);
      putString(out, string);
    }
    break;
  case Type::Object:
  case Type::Array:
    if (type == Type::Array) {
      out.push_back(0x08); // ECMA array
      for (int i = 3; i >= 0; --i)
        out.push_back(static_cast<uint8_t>(members.size() >> (i * 8)));
    } else {
      out.push_back(0x03);
    }
    for (const auto &[key, value] : members) {
      putString(out, key);
      value.encode(out);
    }
    out.push_back(0x00);
    out.push_back(0x00);
    out.push_back(0x09);
    break;
  case Type::Undefined:
    out.push_back(0x06);
    break;
  case Type::Null:
    out.push_back(0x05);
    break;
  }
}

bool PhAmf0::decode(const uint8_t *data, size_t size, size_t &pos,
                    PhAmf0 &out) {
  if (pos >= size)
    return false;
  const uint8_t marker = data[pos++];
  out = PhAmf0{};
  switch (marker) {
  case 0x00: {
    if (pos + 8 > size)
      return false;
    uint64_t bits = 0;
    for (int i = 0; i < 8; ++i)
      bits = (bits << 8) | data[pos + i];
    pos += 8;
    out.type = Type::Number;
    std::memcpy(&out.number, &bits, 8);
    return true;
  }
  case 0x01:
    if (pos >= size)
      return false;
    out.type = Type::Boolean;
    out.boolean = data[pos++] != 0;
    return true;
  case 0x02:
    out.type = Type::String;
    return getString(data, size, pos, out.string);
  case 0x0c:
    out.type = Type::String;
    return getString(data, size, pos, out.string, true);
  case 0x03:
    out.type = Type::Object;
    return getMembers(data, size, pos, out.members);
  case 0x08:
    if (pos + 4 > size)
      return false;
    pos += 4; // count: the end marker is what ends it
    out.type = Type::Array;
    return getMembers(data, size, pos, out.members);
  case 0x0a: {
    if (pos + 4 > size)
      return false;
    uint32_t count = 0;
    for (int i = 0; i < 4; ++i)
      count = (count << 8) | data[pos + i];
    pos += 4;
    out.type = Type::Array;
    for (uint32_t i = 0; i < count; ++i) {
      PhAmf0 element;
      if (!decode(data, size, pos, element))
        return false;
      out.elements.push_back(std::move(element));
    }
    return true;
  }
  case 0x0b: // date: number + time zone
    if (pos + 10 > size)
      return false;
    pos += 10;
    out.type = Type::Undefined;
    return true;
  case 0x05:
    out.type = Type::Null;
    return true;
  case 0x06:
    out.type = Type::Undefined;
    return true;
  default:
    return false;
  }
}

std::vector<PhAmf0> PhAmf0::decodeAll(const uint8_t *data, size_t size) {
  std::vector<PhAmf0> out;
  size_t pos = 0;
  while (pos < size) {
    PhAmf0 value;
    if (!decode(data, size, pos, value))
      break;
    out.push_back(std::move(value));
  }
  return out;
}
