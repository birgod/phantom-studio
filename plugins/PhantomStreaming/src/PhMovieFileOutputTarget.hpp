#pragma once

#include <core/PhDateTime.hpp>
#include "PhEncodedOutputTarget.hpp"
#include "PhMovieFile.hpp"
#include "PhMovieFileReport.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

// One take: the canvas recorded to a new movie file from open to close.
class PhMovieFileOutputTarget : public PhEncodedOutputTarget,
                                private PhMovieFile::Host {
public:
  struct Settings {
    std::string assetName;
    std::string directory; // project:// works
    std::string fileName;  // see fileNameFor()
    PhCanvasEncoder::Settings encoder;
  };

  PhMovieFileOutputTarget(Settings settings,
                          std::shared_ptr<PhMovieFileReport> report);
  ~PhMovieFileOutputTarget() override;

  std::string describe() const override;

  // A pattern's {name}, {date} and {time} filled in, as a file name that is
  // one on every system, ending in .mp4.
  static std::string fileNameFor(const std::string &pattern,
                                 const std::string &assetName,
                                 const PhDateTime &when);
  // `fileName` in `directory`, numbered if that is taken.
  static std::filesystem::path freePath(const std::filesystem::path &directory,
                                        const std::string &fileName);

  // Which frame of a movie at `frameRate` one that came at `seconds` is, after
  // frame `last` (-1 for none): the nearest, or the one after `last` when that
  // is taken by a frame that came a little early. Nothing when the movie is
  // ahead already: pictures come faster than its rate.
  static std::optional<int64_t> frameAt(double seconds, double frameRate,
                                        int64_t last);

protected:
  bool openSink(std::string &error) override;
  PhCanvasEncoder::Sink &sink() override { return _movie; }
  void closeSink() override;
  // HEVC Main 10 in an MP4, with its colour in the sample entry.
  bool protocolCarriesHdr() const override { return true; }
  std::optional<double> frameTime(double seconds, double frameRate) override;
  void encodingFailed(const std::string &why) override;
  void frameLeftOut() override;
  bool wanted() const override { return !_stopped; }

private:
  double now() const override { return timeline(); }
  void progressed() override;
  void reportProgress();
  std::string summary() const;

  std::string _assetName;
  std::string _directory;
  std::string _fileName;
  std::shared_ptr<PhMovieFileReport> _report;
  PhMovieFile _movie;

  int64_t _lastFrame = -1;
  std::string _encodingError;
  std::chrono::steady_clock::time_point _lastReport;
  // Nothing more can be written: no frames are asked for.
  std::atomic<bool> _stopped{false};
};
