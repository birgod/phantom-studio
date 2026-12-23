#include "PhVst3Host.hpp"

#include <algorithm>
#include <cstring>

namespace vst3 {

// ── Bytes ────────────────────────────────────────────────────────────────────

tresult PLUGIN_API PhStream::read(void *to, int32 count, int32 *done) {
  const size_t size = std::min(static_cast<size_t>(std::max(count, 0)),
                               _bytes.size() - std::min(_at, _bytes.size()));
  if (size > 0)
    std::memcpy(to, _bytes.data() + _at, size);
  _at += size;
  if (done)
    *done = static_cast<int32>(size);
  return kResultOk;
}

tresult PLUGIN_API PhStream::write(void *from, int32 count, int32 *done) {
  const size_t size = static_cast<size_t>(std::max(count, 0));
  if (size > 0) {
    if (_at + size > _bytes.size())
      _bytes.resize(_at + size);
    std::memcpy(_bytes.data() + _at, from, size);
  }
  _at += size;
  if (done)
    *done = static_cast<int32>(size);
  return kResultOk;
}

tresult PLUGIN_API PhStream::seek(int64 to, int32 mode, int64 *result) {
  const int64 from = mode == kIBSeekCur   ? static_cast<int64>(_at)
                     : mode == kIBSeekEnd ? static_cast<int64>(_bytes.size())
                                          : 0;
  if (from + to < 0 || from + to > static_cast<int64>(_bytes.size()))
    return kInvalidArgument;
  _at = static_cast<size_t>(from + to);
  if (result)
    *result = from + to;
  return kResultOk;
}

tresult PLUGIN_API PhStream::tell(int64 *at) {
  if (!at)
    return kInvalidArgument;
  *at = static_cast<int64>(_at);
  return kResultOk;
}

// ── Messages ─────────────────────────────────────────────────────────────────

template <typename T> const T *PhAttributes::find(AttrID id) const {
  const auto found = _values.find(std::string_view(id ? id : ""));
  return found != _values.end() ? std::get_if<T>(&found->second) : nullptr;
}

tresult PLUGIN_API PhAttributes::setInt(AttrID id, int64 value) {
  _values.insert_or_assign(id ? id : "", value);
  return kResultOk;
}
tresult PLUGIN_API PhAttributes::getInt(AttrID id, int64 &value) {
  const auto *found = find<int64>(id);
  if (!found)
    return kResultFalse;
  value = *found;
  return kResultOk;
}
tresult PLUGIN_API PhAttributes::setFloat(AttrID id, double value) {
  _values.insert_or_assign(id ? id : "", value);
  return kResultOk;
}
tresult PLUGIN_API PhAttributes::getFloat(AttrID id, double &value) {
  const auto *found = find<double>(id);
  if (!found)
    return kResultFalse;
  value = *found;
  return kResultOk;
}
tresult PLUGIN_API PhAttributes::setString(AttrID id, const Vst::TChar *text) {
  _values.insert_or_assign(id ? id : "", std::u16string(text ? text : u""));
  return kResultOk;
}
tresult PLUGIN_API PhAttributes::getString(AttrID id, Vst::TChar *text,
                                           uint32 sizeInBytes) {
  const auto *found = find<std::u16string>(id);
  const size_t room = sizeInBytes / sizeof(Vst::TChar);
  if (!found || room == 0)
    return kResultFalse;
  const size_t size = std::min(found->size(), room - 1);
  std::copy_n(found->data(), size, text);
  text[size] = 0;
  return kResultOk;
}
tresult PLUGIN_API PhAttributes::setBinary(AttrID id, const void *data,
                                           uint32 sizeInBytes) {
  const auto *from = static_cast<const uint8_t *>(data);
  _values.insert_or_assign(
      id ? id : "",
      std::vector<uint8_t>(from, from + (from ? sizeInBytes : 0)));
  return kResultOk;
}
tresult PLUGIN_API PhAttributes::getBinary(AttrID id, const void *&data,
                                           uint32 &sizeInBytes) {
  const auto *found = find<std::vector<uint8_t>>(id);
  if (!found)
    return kResultFalse;
  data = found->data();
  sizeInBytes = static_cast<uint32>(found->size());
  return kResultOk;
}

PhApplication &PhApplication::instance() {
  static PhApplication application;
  return application;
}

tresult PLUGIN_API PhApplication::getName(Vst::String128 name) {
  constexpr char16_t kName[] = u"Phantom Studio";
  std::copy(std::begin(kName), std::end(kName), name);
  return kResultOk;
}

tresult PLUGIN_API PhApplication::createInstance(TUID id, TUID iid,
                                                 void **made) {
  const auto isOne = [&](const FUID &of) {
    return FUnknownPrivate::iidEqual(id, of.toTUID()) &&
           FUnknownPrivate::iidEqual(iid, of.toTUID());
  };
  *made = nullptr;
  if (isOne(Vst::IMessage::iid))
    *made = static_cast<Vst::IMessage *>(new PhMessage());
  else if (isOne(Vst::IAttributeList::iid))
    *made = static_cast<Vst::IAttributeList *>(new PhAttributes());
  return *made ? kResultOk : kResultFalse;
}

// ── A block's values and events ──────────────────────────────────────────────

bool PhPoints::last(Vst::ParamValue &value) const {
  if (_count == 0)
    return false;
  value = _points[_count - 1].value;
  return true;
}

tresult PLUGIN_API PhPoints::getPoint(int32 index, int32 &offset,
                                      Vst::ParamValue &value) {
  if (index < 0 || index >= _count)
    return kInvalidArgument;
  offset = _points[index].offset;
  value = _points[index].value;
  return kResultOk;
}

tresult PLUGIN_API PhPoints::addPoint(int32 offset, Vst::ParamValue value,
                                      int32 &index) {
  if (_count == 0 || (_points[_count - 1].offset != offset && _count < kRoom))
    ++_count;
  index = _count - 1;
  _points[index] = {offset, value};
  return kResultOk;
}

void PhChanges::add(Vst::ParamID id, int offset, double value) {
  int32 index = 0;
  if (auto *queue = addParameterData(id, index))
    queue->addPoint(offset, value, index);
}

Vst::IParamValueQueue *PLUGIN_API PhChanges::getParameterData(int32 index) {
  return index >= 0 && index < _count ? &_queues[static_cast<size_t>(index)]
                                      : nullptr;
}

Vst::IParamValueQueue *PLUGIN_API
PhChanges::addParameterData(const Vst::ParamID &id, int32 &index) {
  for (index = 0; index < _count; ++index)
    if (_queues[static_cast<size_t>(index)].getParameterId() == id)
      return &_queues[static_cast<size_t>(index)];
  if (static_cast<size_t>(_count) == _queues.size())
    return nullptr;
  ++_count;
  _queues[static_cast<size_t>(index)].begin(id);
  return &_queues[static_cast<size_t>(index)];
}

tresult PLUGIN_API PhEvents::getEvent(int32 index, Vst::Event &event) {
  if (index < 0 || index >= _count)
    return kInvalidArgument;
  event = _events[static_cast<size_t>(index)];
  return kResultOk;
}

tresult PLUGIN_API PhEvents::addEvent(Vst::Event &event) {
  if (static_cast<size_t>(_count) == _events.size())
    return kResultFalse;
  _events[static_cast<size_t>(_count++)] = event;
  return kResultOk;
}

// ── Texts and ids ────────────────────────────────────────────────────────────

std::string phTextOf(const char16_t *text, size_t room) {
  std::string out;
  for (size_t i = 0; i < room && text[i] != 0; ++i) {
    uint32_t code = text[i];
    if (code >= 0xd800 && code < 0xdc00 && i + 1 < room &&
        text[i + 1] >= 0xdc00 && text[i + 1] < 0xe000)
      code = 0x10000 + ((code - 0xd800) << 10) + (text[++i] - 0xdc00);
    else if (code >= 0xd800 && code < 0xe000)
      code = 0xfffd; // half of one
    if (code < 0x80) {
      out += static_cast<char>(code);
    } else if (code < 0x800) {
      out += static_cast<char>(0xc0 | code >> 6);
      out += static_cast<char>(0x80 | (code & 0x3f));
    } else if (code < 0x10000) {
      out += static_cast<char>(0xe0 | code >> 12);
      out += static_cast<char>(0x80 | (code >> 6 & 0x3f));
      out += static_cast<char>(0x80 | (code & 0x3f));
    } else {
      out += static_cast<char>(0xf0 | code >> 18);
      out += static_cast<char>(0x80 | (code >> 12 & 0x3f));
      out += static_cast<char>(0x80 | (code >> 6 & 0x3f));
      out += static_cast<char>(0x80 | (code & 0x3f));
    }
  }
  return out;
}

namespace {

// Windows has the first half of an id in another order.
#if COM_COMPATIBLE
constexpr int kOrder[16] = {3, 2, 1,  0,  5,  4,  7,  6,
                            8, 9, 10, 11, 12, 13, 14, 15};
#else
constexpr int kOrder[16] = {0, 1, 2,  3,  4,  5,  6,  7,
                            8, 9, 10, 11, 12, 13, 14, 15};
#endif

} // namespace

std::string phDigitsOf(const TUID id) {
  constexpr char kDigits[] = "0123456789ABCDEF";
  std::string out;
  for (const int at : kOrder) {
    const auto byte = static_cast<uint8_t>(id[at]);
    out += kDigits[byte >> 4];
    out += kDigits[byte & 15];
  }
  return out;
}

bool phIdOf(const std::string &digits, TUID id) {
  if (digits.size() != 32)
    return false;
  const auto valueOf = [](char digit) {
    return digit >= '0' && digit <= '9'   ? digit - '0'
           : digit >= 'A' && digit <= 'F' ? digit - 'A' + 10
           : digit >= 'a' && digit <= 'f' ? digit - 'a' + 10
                                          : -1;
  };
  for (size_t i = 0; i < 16; ++i) {
    const int high = valueOf(digits[i * 2]);
    const int low = valueOf(digits[i * 2 + 1]);
    if (high < 0 || low < 0)
      return false;
    id[kOrder[i]] = static_cast<char>(high << 4 | low);
  }
  return true;
}

} // namespace vst3
