#pragma once

#include "codec/3d/Ph3dCodec.hpp"

#include <memory>
#include <mutex>
#include <string>
#include <vector>

class PhAlembicArchive;
struct PhAlembicReadOptions;

// Models from .abc files: what stands where and how it goes, meshes whose
// points move by themselves, curves and cameras.
class PhAlembicCodec : public Ph3dCodecInterface {
public:
  PhAlembicCodec();
  ~PhAlembicCodec() override;

  const char *name() const override;
  const std::vector<std::string> &extensions() const override;
  bool decode(const std::string &filepath, Ph3dDecodeResult &out,
              const Ph3dDecodeParams &params = {}) const override;
  bool decodeMoment(const std::string &filepath, const Ph3dDecodeParams &params,
                    const std::string &key, size_t index, Ph3dDecodeMoment &out,
                    std::string &error) const override;

private:
  // The file, which stays open for the next moment of it; opened again when it
  // was written since.
  std::shared_ptr<const PhAlembicArchive>
  archive(const std::string &filepath, const Ph3dDecodeParams &params) const;

  struct Open;
  mutable std::mutex _mutex;
  mutable std::vector<std::unique_ptr<Open>> _open; // the last used first
};
