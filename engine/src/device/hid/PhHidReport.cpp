#include "device/hid/PhHidReport.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <optional>
#include <utility>

namespace {

// More than any device a person holds has; a description that says so is wrong.
constexpr size_t kMostValues = 512;
constexpr uint32_t kMostBits = 8 * 4096;

constexpr uint16_t kDesktop = 0x01, kKeyboard = 0x07, kButton = 0x09,
                   kConsumer = 0x0C, kMakers = 0xFF00, kHat = 0x39;
// All there can be of a page.
constexpr size_t kMostUsages = 65536;

struct Known {
  uint16_t page, usage;
  const char *name;
};
constexpr Known kKnown[] = {
    {kDesktop, 0x30, "x"},           {kDesktop, 0x31, "y"},
    {kDesktop, 0x32, "z"},           {kDesktop, 0x33, "rx"},
    {kDesktop, 0x34, "ry"},          {kDesktop, 0x35, "rz"},
    {kDesktop, 0x36, "slider"},      {kDesktop, 0x37, "dial"},
    {kDesktop, 0x38, "wheel"},       {kDesktop, kHat, "hat"},
    {kDesktop, 0x3D, "start"},       {kDesktop, 0x3E, "select"},
    {kDesktop, 0x90, "up"},          {kDesktop, 0x91, "down"},
    {kDesktop, 0x92, "right"},       {kDesktop, 0x93, "left"},
    {0x02, 0xB0, "aileron"},         {0x02, 0xB8, "elevator"},
    {0x02, 0xBA, "rudder"},          {0x02, 0xBB, "throttle"},
    {0x02, 0xC4, "accelerator"},     {0x02, 0xC5, "brake"},
    {0x02, 0xC6, "clutch"},          {0x02, 0xC7, "shifter"},
    {0x02, 0xC8, "steering"},        {0x0B, 0x20, "offHook"},
    {0x0B, 0x2F, "phoneMute"},       {kConsumer, 0xB5, "next"},
    {kConsumer, 0xB6, "previous"},   {kConsumer, 0xB7, "stop"},
    {kConsumer, 0xCD, "playPause"},  {kConsumer, 0xE0, "volume"},
    {kConsumer, 0xE2, "mute"},       {kConsumer, 0xE9, "volumeUp"},
    {kConsumer, 0xEA, "volumeDown"}, {0x0D, 0x30, "pressure"},
    {0x0D, 0x32, "inRange"},         {0x0D, 0x3D, "tiltX"},
    {0x0D, 0x3E, "tiltY"},           {0x0D, 0x42, "touching"},
    {0x0D, 0x44, "barrel"},          {0x0D, 0x51, "contact"},
    {0x0D, 0x54, "contacts"},
};

int64_t signedOf(uint32_t data, uint32_t size) {
  switch (size) {
  case 1:
    return static_cast<int8_t>(data);
  case 2:
    return static_cast<int16_t>(data);
  default:
    return static_cast<int32_t>(data);
  }
}

// `bits` of them from `bit` on, the lowest first; false when the report ends
// before.
bool numberAt(std::span<const uint8_t> data, uint32_t bit, uint32_t bits,
              uint64_t &out) {
  if (uint64_t(bit) + bits > uint64_t(data.size()) * 8)
    return false;
  out = 0;
  for (uint32_t i = 0; i < bits; ++i, ++bit)
    out |= uint64_t((data[bit / 8] >> (bit % 8)) & 1u) << i;
  return true;
}

int64_t signExtended(uint64_t value, uint32_t bits) {
  const uint64_t sign = uint64_t(1) << (bits - 1);
  return static_cast<int64_t>(value ^ sign) - static_cast<int64_t>(sign);
}

} // namespace

std::string PhHidReport::nameOf(uint16_t page, uint16_t usage) {
  if (page == kButton)
    return std::format("button{}", usage);
  for (const Known &known : kKnown)
    if (known.page == page && known.usage == usage)
      return known.name;
  // A maker's own.
  if (page >= kMakers)
    return std::format("data{}", usage);
  return std::format("u{:04x}_{:04x}", page, usage);
}

size_t PhHidReport::valueFor(const std::string &name) {
  _names.push_back(name);
  _values.push_back(0.0);
  _isTold.push_back(0);
  return _names.size() - 1;
}

bool PhHidReport::set(size_t value, double to) {
  const bool isNew = !_isTold[value] || _values[value] != to;
  _isTold[value] = 1;
  _values[value] = to;
  return isNew;
}

PhHidReport::PhHidReport(std::span<const uint8_t> descriptor) {
  // What holds until it is said anew, and what only for the next field.
  struct Global {
    uint16_t page = 0;
    uint32_t least = 0, leastSize = 0, most = 0, mostSize = 0;
    uint32_t size = 0, count = 0;
    uint8_t report = 0;
  } global;
  std::vector<Global> pushed;
  struct Usage {
    uint16_t page, usage;
  };
  std::vector<Usage> usages;
  std::optional<Usage> from;
  std::array<uint32_t, 256> used{}; // bits so far, by report

  const auto usageOf = [&](uint32_t data, uint32_t size) {
    return size == 4 ? Usage{static_cast<uint16_t>(data >> 16),
                             static_cast<uint16_t>(data)}
                     : Usage{global.page, static_cast<uint16_t>(data)};
  };
  std::vector<std::pair<std::string, int>> named;
  // The second x is x2.
  const auto unique = [&](const std::string &name) {
    for (auto &[held, times] : named)
      if (held == name)
        return std::format("{}{}{}", name,
                           name.back() >= '0' && name.back() <= '9' ? "_" : "",
                           ++times);
    named.emplace_back(name, 1);
    return name;
  };

  const auto addInput = [&](uint32_t flags) {
    const bool isPadding = flags & 1u, isVariable = flags & 2u,
               isRelative = flags & 4u;
    uint32_t &bit = used[global.report];
    const uint64_t total = uint64_t(global.size) * global.count;
    if (bit + total > kMostBits)
      return false;
    const uint32_t start = bit;
    bit += static_cast<uint32_t>(total);
    if (isPadding || global.size == 0 || global.size > 32 || usages.empty())
      return true;
    Field field;
    field.report = global.report;
    field.bits = global.size;
    field.isRelative = isRelative;
    field.least = signedOf(global.least, global.leastSize);
    field.most = signedOf(global.most, global.mostSize);
    // 255 in one byte is not -1.
    if (field.least >= 0 && field.most < field.least)
      field.most = global.most;
    if (!isVariable) {
      if (usages.front().page == kKeyboard) {
        _hasKeys = true;
        return true;
      }
      field.isList = true;
      field.page = usages.front().page;
      auto held = std::make_shared<std::vector<uint16_t>>();
      for (const Usage &usage : usages)
        held->push_back(usage.usage);
      field.usages = std::move(held);
      for (uint32_t i = 0; i < global.count && _fields.size() < kMostValues;
           ++i) {
        field.bit = start + i * global.size;
        _fields.push_back(field);
      }
      return true;
    }
    for (uint32_t i = 0; i < global.count && _names.size() < kMostValues; ++i) {
      // The last goes for all that are left.
      const Usage &usage = usages[std::min<size_t>(i, usages.size() - 1)];
      if (usage.page == kKeyboard) {
        _hasKeys = true;
        continue;
      }
      field.bit = start + i * global.size;
      field.page = usage.page;
      field.usage = usage.usage;
      // A maker's own are often one usage for all of them.
      field.value = valueFor(unique(
          usage.page >= kMakers ? "data" : nameOf(usage.page, usage.usage)));
      _fields.push_back(field);
    }
    return true;
  };

  size_t at = 0;
  while (at < descriptor.size()) {
    const uint8_t prefix = descriptor[at];
    if (prefix == 0xFE) { // a long item, which nothing uses
      if (at + 1 >= descriptor.size())
        break;
      at += size_t(3) + descriptor[at + 1];
      continue;
    }
    const uint32_t size = (prefix & 3u) == 3u ? 4u : (prefix & 3u);
    if (at + 1 + size > descriptor.size())
      break;
    uint32_t data = 0;
    for (uint32_t i = 0; i < size; ++i)
      data |= uint32_t(descriptor[at + 1 + i]) << (8 * i);
    at += size_t(1) + size;

    const uint32_t kind = (prefix >> 2) & 3u, tag = prefix >> 4;
    if (kind == 0) {
      if (tag == 0x8 && !addInput(data))
        break;
      usages.clear();
      from.reset();
    } else if (kind == 1) {
      switch (tag) {
      case 0x0:
        global.page = static_cast<uint16_t>(data);
        break;
      case 0x1:
        global.least = data;
        global.leastSize = size;
        break;
      case 0x2:
        global.most = data;
        global.mostSize = size;
        break;
      case 0x7:
        global.size = data;
        break;
      case 0x8:
        global.report = static_cast<uint8_t>(data);
        _isNumbered = true;
        break;
      case 0x9:
        global.count = data;
        break;
      case 0xA:
        if (pushed.size() < 32)
          pushed.push_back(global);
        break;
      case 0xB:
        if (!pushed.empty()) {
          global = pushed.back();
          pushed.pop_back();
        }
        break;
      default:
        break;
      }
    } else if (kind == 2) {
      if (tag == 0x0) {
        usages.push_back(usageOf(data, size));
      } else if (tag == 0x1) {
        from = usageOf(data, size);
      } else if (tag == 0x2 && from) {
        // Up to 65536 of them, for a list that may hold any.
        const Usage last = usageOf(data, size);
        for (uint32_t usage = from->usage;
             usage <= last.usage && usages.size() < kMostUsages; ++usage)
          usages.push_back({last.page, static_cast<uint16_t>(usage)});
        from.reset();
      }
    }
  }
}

bool PhHidReport::take(std::span<const uint8_t> report, bool scaled) {
  if (_fields.empty())
    return !_hasKeys && takeBytes(report, scaled);
  uint8_t number = 0;
  if (_isNumbered) {
    if (report.empty())
      return false;
    number = report.front();
    report = report.subspan(1);
  }
  bool changed = takeLists(number, report);
  for (const Field &field : _fields) {
    if (field.report != number || field.isList)
      continue;
    uint64_t bits = 0;
    if (!numberAt(report, field.bit, field.bits, bits))
      continue;
    const int64_t value = field.least < 0 ? signExtended(bits, field.bits)
                                          : static_cast<int64_t>(bits);
    if (field.isRelative) {
      changed |= set(field.value, _values[field.value] + double(value));
      continue;
    }
    const bool isWithin = field.most <= field.least ||
                          (value >= field.least && value <= field.most);
    const bool isHat = field.page == kDesktop && field.usage == kHat;
    double told = static_cast<double>(value);
    if (scaled && isHat) {
      const double turns = static_cast<double>(field.most - field.least + 1);
      told = isWithin && turns > 0.0
                 ? static_cast<double>(value - field.least) * 360.0 / turns
                 : -1.0;
    } else if (!isWithin) {
      continue; // how a device says that it has none now
    } else if (scaled && field.most > field.least) {
      const double share = static_cast<double>(value - field.least) /
                           static_cast<double>(field.most - field.least);
      told = field.least < 0 ? share * 2.0 - 1.0 : share;
    }
    changed |= set(field.value, told);
  }
  return changed;
}

// What the lists of one report hold is on, and what they held before is not.
bool PhHidReport::takeLists(uint8_t number, std::span<const uint8_t> data) {
  std::vector<std::string> on;
  bool isAny = false;
  for (const Field &field : _fields) {
    uint64_t bits = 0;
    if (!field.isList || field.report != number ||
        !numberAt(data, field.bit, field.bits, bits))
      continue;
    isAny = true;
    const int64_t which = (field.least < 0 ? signExtended(bits, field.bits)
                                           : static_cast<int64_t>(bits)) -
                          field.least;
    if (which < 0 || which >= static_cast<int64_t>(field.usages->size()))
      continue;
    // 0 is the usage of nothing.
    if (const uint16_t usage = (*field.usages)[static_cast<size_t>(which)])
      on.push_back(nameOf(field.page, usage));
  }
  if (!isAny)
    return false;
  bool changed = false;
  for (const std::string &name : on)
    if (std::ranges::find(_lists, name, &List::name) == _lists.end() &&
        _names.size() < kMostValues)
      _lists.push_back({name, number, valueFor(name)});
  for (const List &list : _lists)
    if (list.report == number)
      changed |= set(list.value,
                     std::ranges::find(on, list.name) != on.end() ? 1.0 : 0.0);
  return changed;
}

// Of a device that does not describe itself, or as something with no input.
bool PhHidReport::takeBytes(std::span<const uint8_t> report, bool scaled) {
  bool changed = false;
  for (size_t i = 0; i < std::min(report.size(), kMostValues); ++i) {
    const size_t value =
        i < _names.size() ? i : valueFor(std::format("byte{}", i + 1));
    changed |= set(value, scaled ? report[i] / 255.0 : report[i]);
  }
  return changed;
}
