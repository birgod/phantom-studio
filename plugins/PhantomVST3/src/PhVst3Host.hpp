#pragma once

// What a VST3 plugin finds on our side: objects of ours behind the interfaces
// it asks for.

#include <atomic>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <variant>
#include <vector>

#include <pluginterfaces/base/funknown.h>
#include <pluginterfaces/base/ibstream.h>
#include <pluginterfaces/vst/ivstattributes.h>
#include <pluginterfaces/vst/ivstevents.h>
#include <pluginterfaces/vst/ivsthostapplication.h>
#include <pluginterfaces/vst/ivstmessage.h>
#include <pluginterfaces/vst/ivstparameterchanges.h>

namespace vst3 {

using namespace Steinberg;

// `self` as one of the interfaces it has, by their ids; as FUnknown, it is the
// first of them.
template <typename First, typename... I>
tresult phFindInterface(First *self, const TUID iid, void **found, I *...more) {
  *found = nullptr;
  if (FUnknownPrivate::iidEqual(iid, First::iid.toTUID()) ||
      FUnknownPrivate::iidEqual(iid, FUnknown::iid.toTUID()))
    *found = self;
  (void)((!*found && FUnknownPrivate::iidEqual(iid, I::iid.toTUID())
              ? (*found = more, true)
              : false) ||
         ...);
  if (!*found)
    return kNoInterface;
  self->addRef();
  return kResultOk;
}

// One that belongs to somebody here, however many the plugin thinks hold it.
template <typename First, typename... I>
class PhOwned : public First, public I... {
public:
  virtual ~PhOwned() = default;
  tresult PLUGIN_API queryInterface(const TUID iid, void **found) override {
    return phFindInterface<First, I...>(this, iid, found,
                                        static_cast<I *>(this)...);
  }
  uint32 PLUGIN_API addRef() override { return 1000; }
  uint32 PLUGIN_API release() override { return 1000; }
};

// One that is gone when nobody holds it any more. It begins with one who does.
template <typename First, typename... I>
class PhCounted : public First, public I... {
private:
  std::atomic<uint32> _held{1};

public:
  virtual ~PhCounted() = default;
  tresult PLUGIN_API queryInterface(const TUID iid, void **found) override {
    return phFindInterface<First, I...>(this, iid, found,
                                        static_cast<I *>(this)...);
  }
  uint32 PLUGIN_API addRef() override { return ++_held; }
  uint32 PLUGIN_API release() override {
    const uint32 left = --_held;
    if (left == 0)
      delete this;
    return left;
  }
};

// Bytes, read or written.
class PhStream final : public PhCounted<IBStream> {
private:
  std::vector<uint8_t> _bytes;
  size_t _at = 0;

public:
  PhStream() = default;
  explicit PhStream(std::span<const uint8_t> bytes)
      : _bytes(bytes.begin(), bytes.end()) {}

  const std::vector<uint8_t> &bytes() const { return _bytes; }

  tresult PLUGIN_API read(void *to, int32 count, int32 *done) override;
  tresult PLUGIN_API write(void *from, int32 count, int32 *done) override;
  tresult PLUGIN_API seek(int64 to, int32 mode, int64 *result) override;
  tresult PLUGIN_API tell(int64 *at) override;
};

class PhAttributes final : public PhCounted<Vst::IAttributeList> {
private:
  using Value =
      std::variant<int64, double, std::u16string, std::vector<uint8_t>>;
  std::map<std::string, Value, std::less<>> _values;

  template <typename T> const T *find(AttrID id) const;

public:
  tresult PLUGIN_API setInt(AttrID id, int64 value) override;
  tresult PLUGIN_API getInt(AttrID id, int64 &value) override;
  tresult PLUGIN_API setFloat(AttrID id, double value) override;
  tresult PLUGIN_API getFloat(AttrID id, double &value) override;
  tresult PLUGIN_API setString(AttrID id, const Vst::TChar *text) override;
  tresult PLUGIN_API getString(AttrID id, Vst::TChar *text,
                               uint32 sizeInBytes) override;
  tresult PLUGIN_API setBinary(AttrID id, const void *data,
                               uint32 sizeInBytes) override;
  tresult PLUGIN_API getBinary(AttrID id, const void *&data,
                               uint32 &sizeInBytes) override;
};

// What the two halves of a plugin send one another.
class PhMessage final : public PhCounted<Vst::IMessage> {
private:
  std::string _id;
  PhAttributes *_attributes = new PhAttributes();

public:
  ~PhMessage() override { _attributes->release(); }
  FIDString PLUGIN_API getMessageID() override { return _id.c_str(); }
  void PLUGIN_API setMessageID(FIDString id) override { _id = id ? id : ""; }
  Vst::IAttributeList *PLUGIN_API getAttributes() override {
    return _attributes;
  }
};

class PhApplication final : public PhOwned<Vst::IHostApplication> {
public:
  static PhApplication &instance();
  tresult PLUGIN_API getName(Vst::String128 name) override;
  tresult PLUGIN_API createInstance(TUID id, TUID iid, void **made) override;
};

// The values one parameter takes within a block. Realtime-safe: what there is
// no more room for replaces the last.
class PhPoints final : public PhOwned<Vst::IParamValueQueue> {
private:
  struct Point {
    int32 offset = 0;
    Vst::ParamValue value = 0.0;
  };
  static constexpr int32 kRoom = 32;
  Vst::ParamID _id = 0;
  Point _points[kRoom];
  int32 _count = 0;

public:
  void begin(Vst::ParamID id) {
    _id = id;
    _count = 0;
  }
  // The last of them; false when there is none.
  bool last(Vst::ParamValue &value) const;

  Vst::ParamID PLUGIN_API getParameterId() override { return _id; }
  int32 PLUGIN_API getPointCount() override { return _count; }
  tresult PLUGIN_API getPoint(int32 index, int32 &offset,
                              Vst::ParamValue &value) override;
  tresult PLUGIN_API addPoint(int32 offset, Vst::ParamValue value,
                              int32 &index) override;
};

class PhChanges final : public PhOwned<Vst::IParameterChanges> {
private:
  std::vector<PhPoints> _queues = std::vector<PhPoints>(512);
  int32 _count = 0;

public:
  void clear() { _count = 0; }
  void add(Vst::ParamID id, int offset, double value);

  int32 PLUGIN_API getParameterCount() override { return _count; }
  Vst::IParamValueQueue *PLUGIN_API getParameterData(int32 index) override;
  Vst::IParamValueQueue *PLUGIN_API addParameterData(const Vst::ParamID &id,
                                                     int32 &index) override;
};

class PhEvents final : public PhOwned<Vst::IEventList> {
private:
  std::vector<Vst::Event> _events = std::vector<Vst::Event>(1024);
  int32 _count = 0;

public:
  void clear() { _count = 0; }
  std::span<const Vst::Event> all() const {
    return {_events.data(), static_cast<size_t>(_count)};
  }

  int32 PLUGIN_API getEventCount() override { return _count; }
  tresult PLUGIN_API getEvent(int32 index, Vst::Event &event) override;
  tresult PLUGIN_API addEvent(Vst::Event &event) override;
};

// UTF-16, up to its end or `room`.
std::string phTextOf(const char16_t *text, size_t room);
// A class of a factory by its id, the same on every system: 32 digits.
std::string phDigitsOf(const TUID id);
bool phIdOf(const std::string &digits, TUID id);

} // namespace vst3
