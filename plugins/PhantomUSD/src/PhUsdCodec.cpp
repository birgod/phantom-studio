#include "PhUsdCodec.hpp"

#include "reflection/PhReflection.hpp"
#include "PhUsdMotion.hpp"
#include "PhUsdReader.hpp"

#include <algorithm>
#include <exception>
#include <map>
#include <string>
#include <utility>

namespace {

// What nothing was read of for so long is closed when another is opened.
constexpr std::chrono::minutes kIdle{2};

PhUsdReadOptions optionsOf(const Ph3dDecodeParams &params) {
  PhUsdReadOptions options;
  if (const auto it = params.find("upAxis"); it != params.end())
    options.zUp = it->second.toString() == "z";
  if (const auto it = params.find("unitScale");
      it != params.end() && it->second.toDouble() > 0.0)
    options.metersPerUnit = it->second.toDouble();
  if (const auto it = params.find("variants"); it != params.end())
    if (const auto picks = it->second.getAs<std::map<std::string, PhVariant>>())
      for (const auto &[set, pick] : *picks)
        if (pick.isString() && !pick.toString().empty())
          options.variants[set] = pick.toString();
  return options;
}

} // namespace

struct PhUsdCodec::Open {
  std::string filepath;
  PhUsdReadOptions options;
  std::shared_ptr<const PhUsdMotion> motion;
  std::atomic<Clock::time_point> used = Clock::now();
};

// Has the file to itself to open. Others go on with theirs.
class PhUsdCodec::Turn {
public:
  Turn(const PhUsdCodec &codec, const std::string &filepath)
      : _codec(codec), _filepath(filepath) {
    std::unique_lock lock(_codec._turns);
    _codec._turnEnds.wait(
        lock, [this] { return _codec._opening.insert(_filepath).second; });
  }
  ~Turn() {
    {
      const std::lock_guard lock(_codec._turns);
      _codec._opening.erase(_filepath);
    }
    _codec._turnEnds.notify_all();
  }
  Turn(const Turn &) = delete;
  Turn &operator=(const Turn &) = delete;

private:
  const PhUsdCodec &_codec;
  const std::string &_filepath;
};

PhUsdCodec::PhUsdCodec() = default;
PhUsdCodec::~PhUsdCodec() = default;

const char *PhUsdCodec::name() const { return "usd"; }

const std::vector<std::string> &PhUsdCodec::extensions() const {
  static const std::vector<std::string> extensions{"usd", "usda", "usdc",
                                                   "usdz"};
  return extensions;
}

bool PhUsdCodec::read(const std::string &filepath,
                      const PhUsdReadOptions &options, bool isAnew,
                      Ph3dDecodeResult &out) const {
  {
    const std::unique_lock lock(_reading);
    const auto now = Clock::now();
    std::erase_if(_open, [&](const auto &open) {
      return (isAnew && open->filepath == filepath) ||
             now - open->used.load() > kIdle || open->motion->isStale();
    });
  }
  auto open = std::make_unique<Open>();
  if (!phUsdRead(filepath, options, out, &open->motion))
    return false;
  if (!open->motion)
    return true;
  open->filepath = filepath;
  open->options = options;
  const std::unique_lock lock(_reading);
  std::erase_if(_open, [&](const auto &other) {
    return other->filepath == filepath && other->options == options;
  });
  _open.push_back(std::move(open));
  return true;
}

const PhUsdMotion *PhUsdCodec::motionOf(const std::string &filepath,
                                        const PhUsdReadOptions &options) const {
  const auto found = std::ranges::find_if(_open, [&](const auto &open) {
    return open->filepath == filepath && open->options == options;
  });
  if (found == _open.end() || (*found)->motion->isStale())
    return nullptr;
  (*found)->used = Clock::now();
  return (*found)->motion.get();
}

bool PhUsdCodec::decode(const std::string &filepath, Ph3dDecodeResult &out,
                        const Ph3dDecodeParams &params) const {
  const Turn turn(*this, filepath);
  return read(filepath, optionsOf(params), true, out);
}

bool PhUsdCodec::decodeMoment(const std::string &filepath,
                              const Ph3dDecodeParams &params,
                              const std::string &key, size_t index,
                              Ph3dDecodeMoment &out, std::string &error) const {
  const PhUsdReadOptions options = optionsOf(params);
  // What is opened here may be closed by who reads the file anew.
  constexpr int kTries = 4;
  try {
    for (int i = 0; i < kTries; ++i) {
      {
        const std::shared_lock lock(_reading);
        if (const PhUsdMotion *motion = motionOf(filepath, options))
          return motion->moment(key, index, out, error);
      }
      const Turn turn(*this, filepath);
      {
        const std::shared_lock lock(_reading);
        if (motionOf(filepath, options))
          continue;
      }
      Ph3dDecodeResult whole;
      if (!read(filepath, options, false, whole)) {
        error = "the file cannot be opened";
        return false;
      }
      if (std::ranges::all_of(whole.primitives, [](const auto &primitive) {
            return primitive.moves.empty();
          })) {
        error = "nothing in the file moves by itself any more";
        return false;
      }
    }
    error = "the file changes all the time";
  } catch (const std::exception &e) {
    error = e.what();
  }
  return false;
}

PH_REGISTRATION {
  PhType<PhUsdCodec>("UsdCodec")
      .module("USD")
      .constructor<>()
      .base<Ph3dCodecInterface>();
}
