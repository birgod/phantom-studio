#include "PhAlembicCodec.hpp"

#include "core/PhLog.hpp"
#include "os/PhFilePath.hpp"
#include "reflection/PhReflection.hpp"
#include "PhAlembicArchive.hpp"

#include <algorithm>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <utility>

namespace {

// More than that are opened in turn.
constexpr size_t kMostOpen = 8;

PhAlembicReadOptions optionsOf(const Ph3dDecodeParams &params) {
  PhAlembicReadOptions options;
  if (const auto it = params.find("upAxis"); it != params.end())
    options.isZUp = it->second.toString() == "z";
  if (const auto it = params.find("unitScale");
      it != params.end() && it->second.toDouble() > 0.0)
    options.metersPerUnit = it->second.toDouble();
  return options;
}

} // namespace

struct PhAlembicCodec::Open {
  std::string filepath;
  PhAlembicReadOptions options;
  std::filesystem::file_time_type written;
  std::uintmax_t size = 0;
  // Of its own, so that one waits for the same file and not for another.
  struct File {
    std::mutex mutex;
    std::shared_ptr<const PhAlembicArchive> archive;
  };
  std::shared_ptr<File> file = std::make_shared<File>();
};

PhAlembicCodec::PhAlembicCodec() = default;
PhAlembicCodec::~PhAlembicCodec() = default;

const char *PhAlembicCodec::name() const { return "alembic"; }

const std::vector<std::string> &PhAlembicCodec::extensions() const {
  static const std::vector<std::string> extensions{"abc"};
  return extensions;
}

std::shared_ptr<const PhAlembicArchive>
PhAlembicCodec::archive(const std::string &filepath,
                        const Ph3dDecodeParams &params) const {
  const PhAlembicReadOptions options = optionsOf(params);
  const std::filesystem::path path = PhFilePath::fromUtf8(filepath);
  std::error_code ec;
  const auto written = std::filesystem::last_write_time(path, ec);
  const auto size = std::filesystem::file_size(path, ec);

  std::shared_ptr<Open::File> file;
  {
    const std::lock_guard lock(_mutex);
    const auto found = std::ranges::find_if(_open, [&](const auto &open) {
      return open->filepath == filepath && open->options == options;
    });
    std::unique_ptr<Open> open;
    if (found != _open.end()) {
      open = std::move(*found);
      _open.erase(found);
    }
    if (!open || open->written != written || open->size != size) {
      open = std::make_unique<Open>();
      open->filepath = filepath;
      open->options = options;
      open->written = written;
      open->size = size;
    }
    file = open->file;
    _open.insert(_open.begin(), std::move(open));
    if (_open.size() > kMostOpen)
      _open.pop_back();
  }
  const std::lock_guard lock(file->mutex);
  if (!file->archive)
    file->archive = std::make_shared<const PhAlembicArchive>(filepath, options);
  return file->archive;
}

bool PhAlembicCodec::decode(const std::string &filepath, Ph3dDecodeResult &out,
                            const Ph3dDecodeParams &params) const {
  try {
    archive(filepath, params)->decode(out);
    return true;
  } catch (const std::exception &e) {
    PH_LOG_ERROR("PhAlembicCodec: cannot read '{}': {}", filepath, e.what());
    return false;
  }
}

bool PhAlembicCodec::decodeMoment(const std::string &filepath,
                                  const Ph3dDecodeParams &params,
                                  const std::string &key, size_t index,
                                  Ph3dDecodeMoment &out,
                                  std::string &error) const {
  try {
    if (archive(filepath, params)->moment(key, index, out))
      return true;
    error = "it is no longer in the file";
  } catch (const std::exception &e) {
    error = e.what();
  }
  return false;
}

PH_REGISTRATION {
  PhType<PhAlembicCodec>("AlembicCodec")
      .module("Alembic")
      .constructor<>()
      .base<Ph3dCodecInterface>();
}
