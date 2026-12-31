#include "serialization/PhFrameCache.hpp"

#include "os/PhFile.hpp"
#include "os/PhFileMounts.hpp"
#include "os/PhFilePath.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <thread>
#include <type_traits>
#include <utility>

#include <zstd.h>

// The file: kMagic, the groups one after the other, the index, and at the end
// where the index begins and kMagic again. All numbers little-endian.

namespace {

static_assert(std::endian::native == std::endian::little);

constexpr std::array<char, 8> kMagic = {'P', 'h', 'F', 'r', 'a', 'm', 'e', '1'};
// Frames in a group come one after the other or not at all: how long it takes
// to be somewhere else in the file, and what is held at once.
constexpr double kGroupSeconds = 0.5;
constexpr size_t kGroupBytes = size_t(64) << 20;
// What may wait to be packed before whoever adds more has to.
constexpr size_t kWaitingBytes = size_t(256) << 20;
constexpr int kLevel = 1;
// Groups held: the one shown, those that come next, and the one before.
constexpr size_t kAhead = 2;
constexpr size_t kHeld = 4;
// What a damaged file cannot have us ask for.
constexpr uint64_t kMostBytes = uint64_t(1) << 32;

template <typename T> void append(std::vector<uint8_t> &out, const T &value) {
  static_assert(std::is_trivially_copyable_v<T>);
  const auto *bytes = reinterpret_cast<const uint8_t *>(&value);
  out.insert(out.end(), bytes, bytes + sizeof(T));
}
void append(std::vector<uint8_t> &out, const std::string &text) {
  append(out, static_cast<uint32_t>(text.size()));
  out.insert(out.end(), text.begin(), text.end());
}

struct Cursor {
  std::span<const uint8_t> left;
  bool isFine = true;

  std::span<const uint8_t> take(size_t size) {
    if (!isFine || size > left.size()) {
      isFine = false;
      return {};
    }
    const auto taken = left.first(size);
    left = left.subspan(size);
    return taken;
  }
  template <typename T> T number() {
    T value{};
    if (const auto bytes = take(sizeof(T)); !bytes.empty())
      std::memcpy(&value, bytes.data(), sizeof(T));
    return value;
  }
  std::string text() {
    const auto bytes = take(number<uint32_t>());
    return {bytes.begin(), bytes.end()};
  }
};

uint32_t wordAt(const uint8_t *bytes, size_t index) {
  uint32_t word;
  std::memcpy(&word, bytes + index * 4, 4);
  return word;
}

// Of numbers that are near what they were a frame before, what changed is
// small: its upper bytes are 0, and next to one another they take no room. So
// all first bytes of all first numbers come first, and so on.
void split(std::span<const std::span<const uint8_t>> frames, uint32_t stride,
           uint8_t *out) {
  std::vector<uint32_t> changed;
  size_t words = 0;
  for (const auto &frame : frames)
    words += frame.size() / 4;
  changed.reserve(words);
  std::span<const uint8_t> before;
  for (const auto &frame : frames) {
    const size_t count = frame.size() / 4;
    const size_t known = std::min(count, before.size() / 4);
    for (size_t i = 0; i < count; ++i) {
      const uint32_t change =
          wordAt(frame.data(), i) - (i < known ? wordAt(before.data(), i) : 0u);
      // Those a little less are as near 0 as those a little more.
      changed.push_back((change << 1) ^ (0u - (change >> 31)));
    }
    before = frame;
  }
  const size_t elements = words / stride;
  for (uint32_t lane = 0; lane < stride; ++lane)
    for (size_t e = 0; e < elements; ++e) {
      const uint32_t word = changed[e * stride + lane];
      for (size_t byte = 0; byte < 4; ++byte)
        out[(lane * 4 + byte) * elements + e] =
            static_cast<uint8_t>(word >> (8 * byte));
    }
}

void join(const uint8_t *in, uint32_t stride,
          std::span<const std::span<uint8_t>> frames) {
  size_t words = 0;
  for (const auto &frame : frames)
    words += frame.size() / 4;
  const size_t elements = words / stride;
  std::vector<uint32_t> changed(words);
  for (uint32_t lane = 0; lane < stride; ++lane) {
    const uint8_t *const from = in + size_t(lane) * 4 * elements;
    for (size_t e = 0; e < elements; ++e)
      changed[e * stride + lane] = uint32_t(from[e]) |
                                   uint32_t(from[elements + e]) << 8 |
                                   uint32_t(from[2 * elements + e]) << 16 |
                                   uint32_t(from[3 * elements + e]) << 24;
  }
  const uint32_t *next = changed.data();
  std::span<const uint8_t> before;
  for (const auto &frame : frames) {
    const size_t count = frame.size() / 4;
    const size_t known = std::min(count, before.size() / 4);
    for (size_t i = 0; i < count; ++i) {
      const uint32_t change = (*next >> 1) ^ (0u - (*next & 1u));
      ++next;
      const uint32_t word =
          change + (i < known ? wordAt(before.data(), i) : 0u);
      std::memcpy(frame.data() + i * 4, &word, 4);
    }
    before = frame;
  }
}

// Of a group in the file.
struct Place {
  uint64_t offset = 0;
  uint64_t packed = 0;
  uint64_t raw = 0;
  uint32_t first = 0; // frame
  uint32_t frames = 0;
  uint32_t tracks = 0; // as many as there were then
};

} // namespace

struct PhFrameCacheGroup {
  std::vector<uint8_t> bytes;
  size_t tracks = 0;
  // Where in those each frame's tracks begin, and one more at the end.
  std::vector<size_t> starts;
};

// ── Writing ──────────────────────────────────────────────────────────────────

struct PhFrameCacheWriter::Impl {
  struct Waiting {
    double seconds = 0.0;
    size_t bytes = 0;
    std::vector<Part> parts;
  };

  std::filesystem::path target, partial;
  std::ofstream out;
  std::unique_ptr<ZSTD_CCtx, decltype(&ZSTD_freeCCtx)> context{
      ZSTD_createCCtx(), &ZSTD_freeCCtx};

  // Both threads', under `mutex`.
  mutable std::mutex mutex;
  std::condition_variable news;
  std::vector<PhFrameCacheTrack> tracks;
  std::deque<Waiting> waiting;
  size_t waitingBytes = 0;
  bool isOver = false;
  std::string error;

  std::atomic<uint64_t> packedBytes{0}, rawBytes{0};
  size_t frames = 0;
  double last = 0.0;

  // The thread's alone.
  uint64_t at = 0;
  std::vector<double> times;
  std::vector<Place> places;
  std::vector<std::vector<std::vector<uint8_t>>> group; // frame, track
  std::vector<double> groupTimes;
  size_t groupBytes = 0;

  std::thread thread;

  void fail(std::string why) {
    const std::lock_guard lock(mutex);
    if (error.empty())
      error = std::move(why);
    news.notify_all();
  }
  bool hasFailed() const {
    const std::lock_guard lock(mutex);
    return !error.empty();
  }

  bool write(const void *bytes, size_t size) {
    out.write(static_cast<const char *>(bytes),
              static_cast<std::streamsize>(size));
    at += size;
    if (out)
      return true;
    fail("The file could not be written: is the disk full?");
    return false;
  }

  void run() {
    for (;;) {
      Waiting next;
      {
        std::unique_lock lock(mutex);
        news.wait(lock, [&] { return isOver || !waiting.empty(); });
        if (waiting.empty())
          break;
        next = std::move(waiting.front());
        waiting.pop_front();
      }
      const size_t taken = next.bytes;
      if (!hasFailed())
        take(std::move(next));
      const std::lock_guard lock(mutex);
      waitingBytes -= taken;
      news.notify_all();
    }
    if (!hasFailed())
      closeGroup();
  }

  void take(Waiting next) {
    std::vector<std::vector<uint8_t>> frame;
    size_t bytes = 0;
    for (Part &part : next.parts) {
      if (part.pack)
        part.pack(part.bytes);
      if (frame.size() <= part.track)
        frame.resize(part.track + 1);
      bytes += part.bytes.size();
      frame[part.track] = std::move(part.bytes);
    }
    if (!group.empty() &&
        (next.seconds - groupTimes.front() >= kGroupSeconds - 1e-9 ||
         groupBytes + bytes > kGroupBytes))
      closeGroup();
    group.push_back(std::move(frame));
    groupTimes.push_back(next.seconds);
    groupBytes += bytes;
  }

  void closeGroup() {
    if (group.empty())
      return;
    std::vector<uint32_t> strides;
    {
      const std::lock_guard lock(mutex);
      for (const auto &track : tracks)
        strides.push_back(track.stride);
    }
    // How large each is, then the tracks, each with all of its frames.
    std::vector<uint8_t> raw;
    raw.reserve(groupBytes + group.size() * strides.size() * 4);
    for (auto &frame : group) {
      frame.resize(strides.size());
      for (const auto &bytes : frame)
        append(raw, static_cast<uint32_t>(bytes.size()));
    }
    for (size_t t = 0; t < strides.size(); ++t) {
      std::vector<std::span<const uint8_t>> of;
      size_t size = 0;
      bool isWhole = strides[t] > 0;
      for (const auto &frame : group) {
        of.emplace_back(frame[t]);
        size += frame[t].size();
        isWhole = isWhole && frame[t].size() % (size_t(strides[t]) * 4) == 0;
      }
      if (strides[t] > 0 && !isWhole)
        return fail("A frame is not as large as its track says.");
      const size_t from = raw.size();
      raw.resize(from + size);
      if (strides[t] > 0) {
        split(of, strides[t], raw.data() + from);
        continue;
      }
      uint8_t *to = raw.data() + from;
      for (const auto &bytes : of) {
        std::ranges::copy(bytes, to);
        to += bytes.size();
      }
    }
    std::vector<uint8_t> packed(ZSTD_compressBound(raw.size()));
    const size_t made = ZSTD_compress2(context.get(), packed.data(),
                                       packed.size(), raw.data(), raw.size());
    if (ZSTD_isError(made))
      return fail("The frames could not be packed.");
    places.push_back({at, made, raw.size(), static_cast<uint32_t>(times.size()),
                      static_cast<uint32_t>(group.size()),
                      static_cast<uint32_t>(strides.size())});
    times.insert(times.end(), groupTimes.begin(), groupTimes.end());
    rawBytes += groupBytes;
    group.clear();
    groupTimes.clear();
    groupBytes = 0;
    if (write(packed.data(), made))
      packedBytes = at;
  }

  // After the thread is done.
  bool writeIndex() {
    std::vector<uint8_t> index;
    append(index, static_cast<uint32_t>(tracks.size()));
    for (const auto &track : tracks) {
      append(index, track.id);
      append(index, track.name);
      append(index, track.kind);
      append(index, track.stride);
    }
    append(index, static_cast<uint32_t>(times.size()));
    for (const double time : times)
      append(index, time);
    append(index, static_cast<uint32_t>(places.size()));
    for (const Place &place : places) {
      append(index, place.offset);
      append(index, place.packed);
      append(index, place.raw);
      append(index, place.first);
      append(index, place.frames);
      append(index, place.tracks);
    }
    const uint64_t from = at;
    if (!write(index.data(), index.size()) || !write(&from, sizeof(from)) ||
        !write(kMagic.data(), kMagic.size()))
      return false;
    out.close();
    if (!out) {
      fail("The file could not be written: is the disk full?");
      return false;
    }
    return true;
  }

  void join() {
    if (!thread.joinable())
      return;
    {
      const std::lock_guard lock(mutex);
      isOver = true;
    }
    news.notify_all();
    thread.join();
  }
};

PhFrameCacheWriter::PhFrameCacheWriter(const std::string &path)
    : _impl(std::make_unique<Impl>()) {
  Impl &d = *_impl;
  d.target = PhFileMounts::toWrite(PhFilePath::resolve(path));
  d.partial = d.target;
  d.partial += ".partial";
  std::error_code ignored;
  if (d.target.has_parent_path())
    std::filesystem::create_directories(d.target.parent_path(), ignored);
  // The sum finds what is damaged and unpacks all the same.
  ZSTD_CCtx_setParameter(d.context.get(), ZSTD_c_compressionLevel, kLevel);
  ZSTD_CCtx_setParameter(d.context.get(), ZSTD_c_checksumFlag, 1);
  d.out.open(d.partial, std::ios::binary | std::ios::trunc);
  if (!d.out)
    d.error = PhFilePath::toUtf8(d.target) + " could not be written.";
  else
    d.write(kMagic.data(), kMagic.size());
  d.thread = std::thread([&d] { d.run(); });
}

PhFrameCacheWriter::~PhFrameCacheWriter() {
  Impl &d = *_impl;
  if (d.partial.empty())
    return;
  // Nobody will have what still waits.
  d.fail("It was not finished.");
  d.join();
  d.out.close();
  std::error_code ignored;
  std::filesystem::remove(d.partial, ignored);
}

size_t PhFrameCacheWriter::addTrack(PhFrameCacheTrack track) {
  const std::lock_guard lock(_impl->mutex);
  _impl->tracks.push_back(std::move(track));
  return _impl->tracks.size() - 1;
}

size_t PhFrameCacheWriter::trackCount() const {
  const std::lock_guard lock(_impl->mutex);
  return _impl->tracks.size();
}

bool PhFrameCacheWriter::add(double seconds, std::vector<Part> parts) {
  Impl &d = *_impl;
  Impl::Waiting next{seconds, 0, std::move(parts)};
  for (const Part &part : next.parts)
    next.bytes += part.bytes.size() + part.held;
  std::unique_lock lock(d.mutex);
  if (d.isOver || (d.frames > 0 && !(seconds > d.last)) ||
      std::ranges::any_of(next.parts, [&](const Part &part) {
        return part.track >= d.tracks.size();
      }))
    return false;
  d.news.wait(lock, [&] {
    return !d.error.empty() || d.waiting.empty() ||
           d.waitingBytes + next.bytes <= kWaitingBytes;
  });
  if (!d.error.empty())
    return false;
  d.last = seconds;
  ++d.frames;
  d.waitingBytes += next.bytes;
  d.waiting.push_back(std::move(next));
  d.news.notify_all();
  return true;
}

bool PhFrameCacheWriter::finish() {
  Impl &d = *_impl;
  if (d.partial.empty())
    return error().empty();
  d.join();
  if (!d.hasFailed() && d.times.empty())
    d.fail("There was nothing to record.");
  if (d.hasFailed() || !d.writeIndex())
    return false; // the rest is thrown away with this
  std::error_code problem;
  std::filesystem::rename(d.partial, d.target, problem);
  if (problem) {
    d.fail(PhFilePath::toUtf8(d.target) + " could not be replaced.");
    return false;
  }
  d.partial.clear();
  return true;
}

std::string PhFrameCacheWriter::error() const {
  const std::lock_guard lock(_impl->mutex);
  return _impl->error;
}
size_t PhFrameCacheWriter::frameCount() const { return _impl->frames; }
uint64_t PhFrameCacheWriter::packedBytes() const { return _impl->packedBytes; }
uint64_t PhFrameCacheWriter::rawBytes() const { return _impl->rawBytes; }

// ── Reading ──────────────────────────────────────────────────────────────────

struct PhFrameCacheReader::Impl {
  PhFile file; // the thread's, once that runs
  std::vector<PhFrameCacheTrack> tracks;
  std::vector<double> times;
  std::vector<Place> places;

  mutable std::mutex mutex;
  std::condition_variable news;
  // In the order they are needed.
  std::vector<size_t> wanted;
  std::map<size_t, std::shared_ptr<const PhFrameCacheGroup>> held;
  std::string error;
  bool isOver = false;
  std::thread thread;

  size_t groupOf(size_t frame) const {
    const auto after = std::ranges::upper_bound(
        places, frame, {}, [](const Place &place) { return place.first; });
    return static_cast<size_t>(after - places.begin()) - 1;
  }

  void run() {
    std::unique_lock lock(mutex);
    for (;;) {
      std::optional<size_t> next;
      news.wait(lock, [&] {
        next.reset();
        for (const size_t group : wanted)
          if (!next && !held.contains(group))
            next = group;
        return isOver || next;
      });
      if (isOver)
        return;
      lock.unlock();
      auto group = read(places[*next]);
      lock.lock();
      if (!group) {
        if (error.empty())
          error = "A part of the file is damaged.";
        // An empty one: nothing is there, and nobody waits for it for ever.
        group = std::make_shared<PhFrameCacheGroup>();
      }
      held[*next] = std::move(group);
      news.notify_all();
    }
  }

  std::shared_ptr<PhFrameCacheGroup> read(const Place &place) {
    std::vector<uint8_t> packed(place.packed);
    if (!file.seek(place.offset) ||
        file.read(packed.data(), packed.size()) != packed.size())
      return nullptr;
    std::vector<uint8_t> raw(place.raw);
    if (ZSTD_decompress(raw.data(), raw.size(), packed.data(), packed.size()) !=
        raw.size())
      return nullptr;
    const size_t frames = place.frames, tracks = place.tracks;
    const size_t head = frames * tracks * 4;
    if (raw.size() < head)
      return nullptr;
    auto group = std::make_shared<PhFrameCacheGroup>();
    group->tracks = tracks;
    group->starts.reserve(frames * tracks + 1);
    size_t whole = 0;
    for (size_t i = 0; i < frames * tracks; ++i) {
      group->starts.push_back(whole);
      whole += wordAt(raw.data(), i);
    }
    group->starts.push_back(whole);
    if (whole != raw.size() - head)
      return nullptr;
    group->bytes.resize(whole);
    const uint8_t *from = raw.data() + head;
    for (size_t t = 0; t < tracks; ++t) {
      std::vector<std::span<uint8_t>> of;
      size_t size = 0;
      const uint32_t stride = this->tracks[t].stride;
      for (size_t f = 0; f < frames; ++f) {
        const size_t i = f * tracks + t;
        const size_t length = group->starts[i + 1] - group->starts[i];
        if (stride > 0 && length % (size_t(stride) * 4) != 0)
          return nullptr;
        of.emplace_back(group->bytes.data() + group->starts[i], length);
        size += length;
      }
      if (stride > 0) {
        join(from, stride, of);
      } else {
        const uint8_t *next = from;
        for (const auto &bytes : of) {
          std::copy_n(next, bytes.size(), bytes.data());
          next += bytes.size();
        }
      }
      from += size;
    }
    return group;
  }

  bool readIndex(std::string &why) {
    const uint64_t size = file.size();
    std::array<char, 8> magic{};
    uint64_t from = 0;
    const auto take = [&](uint64_t at, void *to, size_t bytes) {
      return file.seek(at) &&
             file.read(static_cast<uint8_t *>(to), bytes) == bytes;
    };
    why = "It is not a recording of a simulation.";
    if (size < 24 || !take(0, magic.data(), 8) || magic != kMagic)
      return false;
    why = "It is damaged.";
    if (!take(size - 8, magic.data(), 8) || magic != kMagic ||
        !take(size - 16, &from, 8) || from < 8 || from > size - 16 ||
        size - 16 - from > kMostBytes)
      return false;
    std::vector<uint8_t> index(size - 16 - from);
    if (!take(from, index.data(), index.size()))
      return false;
    Cursor in{index};
    // One at a time, as long as there are any: a number alone is not believed.
    for (auto left = in.number<uint32_t>(); left > 0 && in.isFine; --left) {
      PhFrameCacheTrack track;
      track.id = in.text();
      track.name = in.text();
      track.kind = in.text();
      track.stride = in.number<uint32_t>();
      in.isFine = in.isFine && track.stride <= 1024;
      tracks.push_back(std::move(track));
    }
    for (auto left = in.number<uint32_t>(); left > 0 && in.isFine; --left) {
      const auto time = in.number<double>();
      in.isFine = in.isFine && (times.empty() || time > times.back());
      times.push_back(time);
    }
    uint64_t frames = 0;
    for (auto left = in.number<uint32_t>(); left > 0 && in.isFine; --left) {
      Place place;
      place.offset = in.number<uint64_t>();
      place.packed = in.number<uint64_t>();
      place.raw = in.number<uint64_t>();
      place.first = in.number<uint32_t>();
      place.frames = in.number<uint32_t>();
      place.tracks = in.number<uint32_t>();
      in.isFine = in.isFine && place.offset <= from &&
                  place.packed <= from - place.offset &&
                  place.raw <= kMostBytes && place.first == frames &&
                  place.frames > 0 && place.tracks <= tracks.size();
      frames += place.frames;
      places.push_back(place);
    }
    return in.isFine && frames == times.size() && frames > 0;
  }
};

PhFrameCacheReader::PhFrameCacheReader(std::unique_ptr<Impl> impl)
    : _impl(std::move(impl)) {
  Impl *const d = _impl.get();
  d->thread = std::thread([d] { d->run(); });
}

PhFrameCacheReader::~PhFrameCacheReader() {
  {
    const std::lock_guard lock(_impl->mutex);
    _impl->isOver = true;
  }
  _impl->news.notify_all();
  _impl->thread.join();
}

std::unique_ptr<PhFrameCacheReader>
PhFrameCacheReader::open(const std::string &path, std::string *error) {
  auto impl = std::make_unique<Impl>();
  std::string why = "There is no such file.";
  if (!impl->file.open(path, PhFile::ReadOnly) || !impl->readIndex(why)) {
    if (error)
      *error = why;
    return nullptr;
  }
  return std::unique_ptr<PhFrameCacheReader>(
      new PhFrameCacheReader(std::move(impl)));
}

const std::vector<PhFrameCacheTrack> &PhFrameCacheReader::tracks() const {
  return _impl->tracks;
}
size_t PhFrameCacheReader::frameCount() const { return _impl->times.size(); }
double PhFrameCacheReader::secondsOf(size_t frame) const {
  return _impl->times[std::min(frame, _impl->times.size() - 1)];
}
double PhFrameCacheReader::duration() const { return _impl->times.back(); }

size_t PhFrameCacheReader::frameAt(double seconds) const {
  // What was added up may be a rounding short of it.
  const auto after = std::ranges::upper_bound(_impl->times, seconds + 1e-6);
  return after == _impl->times.begin()
             ? 0
             : static_cast<size_t>(after - _impl->times.begin()) - 1;
}

std::span<const uint8_t> PhFrameCacheReader::Frame::of(size_t track) const {
  const size_t at = _at * (_group ? _group->tracks : 0) + track;
  if (!_group || track >= _group->tracks || at + 1 >= _group->starts.size())
    return {};
  return std::span(_group->bytes)
      .subspan(_group->starts[at], _group->starts[at + 1] - _group->starts[at]);
}

PhFrameCacheReader::Frame PhFrameCacheReader::frame(size_t index, bool waits,
                                                    bool isBackwards,
                                                    bool goesRound,
                                                    Frame *next) {
  Impl &d = *_impl;
  if (index >= d.times.size())
    return {};
  const size_t group = d.groupOf(index);
  const size_t count = d.places.size();
  std::vector<size_t> wanted = {group};
  for (size_t at = group; wanted.size() <= kAhead;) {
    if (const bool isLast = at == (isBackwards ? 0 : count - 1);
        isLast && !goesRound)
      break;
    at = (at + (isBackwards ? count - 1 : 1)) % count;
    if (at == group)
      break;
    wanted.push_back(at);
  }
  std::unique_lock lock(d.mutex);
  if (d.wanted != wanted) {
    d.wanted = std::move(wanted);
    // The one before stays, for whoever goes back and forth.
    for (auto it = d.held.begin();
         it != d.held.end() && d.held.size() >= kHeld;)
      it = std::ranges::count(d.wanted, it->first) == 0 ? d.held.erase(it)
                                                        : std::next(it);
    d.news.notify_all();
  }
  const auto get = [&](size_t index) {
    const size_t group = d.groupOf(index);
    if (waits && std::ranges::count(d.wanted, group) > 0)
      d.news.wait(lock, [&] { return d.held.contains(group); });
    Frame frame;
    if (const auto there = d.held.find(group); there != d.held.end()) {
      frame._group = there->second;
      frame._at = index - d.places[group].first;
    }
    return frame;
  };
  if (next)
    *next = index + 1 < d.times.size() ? get(index + 1) : Frame{};
  return get(index);
}

std::string PhFrameCacheReader::error() const {
  const std::lock_guard lock(_impl->mutex);
  return _impl->error;
}
