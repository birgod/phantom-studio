#pragma once

#include "codec/3d/Ph3dCodec.hpp"
#include "PhUsdReader.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <string>
#include <vector>

// USD stages (.usd, .usda, .usdc, .usdz) as triangle meshes, with the layers
// and textures they name, wherever those are.
//
// A part's key is the path of the prim it comes from, so what is hung on one
// stays there when the file gains another. An instance's parts are the first
// one's, drawn by many nodes.
//
// The moments of what moves by itself are read from a stage that stays open.
//
// Params (all optional), for a stage that does not say itself:
//   upAxis     "y" (default) or "z"
//   unitScale  metres per unit; 0.01 unless given, as USD has it
class PhUsdCodec : public Ph3dCodecInterface {
public:
  PhUsdCodec();
  ~PhUsdCodec() override;

  const char *name() const override;
  const std::vector<std::string> &extensions() const override;
  bool decode(const std::string &filepath, Ph3dDecodeResult &out,
              const Ph3dDecodeParams &params = {}) const override;
  bool decodeMoment(const std::string &filepath, const Ph3dDecodeParams &params,
                    const std::string &key, size_t index, Ph3dDecodeMoment &out,
                    std::string &error) const override;

private:
  using Clock = std::chrono::steady_clock;
  struct Open;
  class Turn;

  // `isAnew`: with nothing kept of how the file was. Not while another reads
  // it, for both would have what the first found (Turn).
  bool read(const std::string &filepath, const PhUsdReadOptions &options,
            bool isAnew, Ph3dDecodeResult &out) const;
  // Null when it is not open, or is another by now. Under `_reading`.
  const PhUsdMotion *motionOf(const std::string &filepath,
                              const PhUsdReadOptions &options) const;

  // Shared by all who read a moment: a stage is let go of only when nobody
  // does, or a file that changed would be read from what it was.
  mutable std::shared_mutex _reading;
  // The files somebody opens now.
  mutable std::mutex _turns;
  mutable std::condition_variable _turnEnds;
  mutable std::set<std::string> _opening;
  mutable std::vector<std::unique_ptr<Open>> _open;
};
