#include "PhMovieFileOutputTarget.hpp"

#include <core/PhLog.hpp>
#include <os/PhFilePath.hpp>

#include <cmath>
#include <format>
#include <system_error>
#include <utility>

namespace {
constexpr auto kBetweenReports = std::chrono::milliseconds(500);

std::string sizeText(uint64_t bytes) {
  const double mb = static_cast<double>(bytes) / (1024 * 1024);
  return mb >= 1024 ? std::format("{:.2f} GB", mb / 1024)
                    : std::format("{:.1f} MB", mb);
}

std::string durationText(double seconds) {
  const auto total = static_cast<int64_t>(seconds);
  return std::format("{}:{:02}:{:02}", total / 3600, total / 60 % 60,
                     total % 60);
}

void replaceAll(std::string &text, const std::string &from,
                const std::string &to) {
  for (size_t at = text.find(from); at != std::string::npos;
       at = text.find(from, at + to.size()))
    text.replace(at, from.size(), to);
}
} // namespace

PhMovieFileOutputTarget::PhMovieFileOutputTarget(
    Settings settings, std::shared_ptr<PhMovieFileReport> report)
    : PhEncodedOutputTarget(settings.encoder),
      _assetName(std::move(settings.assetName)),
      _directory(std::move(settings.directory)),
      _fileName(std::move(settings.fileName)), _report(std::move(report)),
      _movie(*this) {}

PhMovieFileOutputTarget::~PhMovieFileOutputTarget() { close(); }

std::string PhMovieFileOutputTarget::describe() const {
  std::string desc = "Movie File \"" + _assetName + "\"";
  if (!_movie.path().empty())
    desc += " — " + PhFilePath::toUtf8(_movie.path().filename());
  return desc;
}

std::string PhMovieFileOutputTarget::fileNameFor(const std::string &pattern,
                                                 const std::string &assetName,
                                                 const PhDateTime &when) {
  std::string name = pattern.empty() ? "{name} {date} {time}" : pattern;
  replaceAll(
      name, "{date}",
      std::format("{:04}-{:02}-{:02}", when.year(), when.month(), when.day()));
  replaceAll(name, "{time}",
             std::format("{:02}-{:02}-{:02}", when.hour(), when.minute(),
                         when.second()));
  // Last: a name is not a pattern.
  replaceAll(name, "{name}", assetName.empty() ? "Recording" : assetName);
  for (char &c : name)
    if (static_cast<unsigned char>(c) < 0x20 ||
        std::string_view("/\\:*?\"<>|").find(c) != std::string_view::npos)
      c = '_';
  if (!name.ends_with(".mp4"))
    name += ".mp4";
  return name;
}

std::filesystem::path
PhMovieFileOutputTarget::freePath(const std::filesystem::path &directory,
                                  const std::string &fileName) {
  const std::filesystem::path name = PhFilePath::fromUtf8(fileName);
  const std::string stem = PhFilePath::toUtf8(name.stem());
  const std::string extension = PhFilePath::toUtf8(name.extension());
  std::filesystem::path path = directory / name;
  std::error_code ec;
  for (int n = 2; std::filesystem::exists(path, ec); ++n)
    path = directory /
           PhFilePath::fromUtf8(std::format("{}-{}{}", stem, n, extension));
  return path;
}

std::optional<int64_t> PhMovieFileOutputTarget::frameAt(double seconds,
                                                        double frameRate,
                                                        int64_t last) {
  const int64_t nearest = std::llround(seconds * frameRate);
  if (nearest > last)
    return nearest;
  if (nearest == last)
    return last + 1;
  return std::nullopt;
}

bool PhMovieFileOutputTarget::openSink(std::string &error) {
  _lastFrame = -1;
  _encodingError.clear();
  _lastReport = {};
  _stopped = false;
  const auto directory = PhFilePath::resolve(
      _directory.empty() ? "project://recordings" : _directory);
  // Made here, on the main thread, so that two recorders starting at once do
  // not take the same name.
  if (!_movie.open(freePath(directory, fileNameFor(_fileName, _assetName,
                                                   PhDateTime::now())),
                   error)) {
    _report->say(PhDiagnostic::error("Cannot record: " + error));
    error = "cannot record '" + _assetName + "': " + error;
    return false;
  }
  _report->say(PhDiagnostic::info("Waiting for the first picture."));
  PH_LOG_INFO("PhantomStreaming: '{}' records to {} ({})", _assetName,
              PhFilePath::toUtf8(_movie.path()),
              settings().color.isHdr() ? "HDR, HEVC Main 10" : "SDR, H.264");
  return true;
}

void PhMovieFileOutputTarget::closeSink() {
  const std::string file = PhFilePath::toUtf8(_movie.path().filename());
  const bool whole = _movie.close();
  if (!_movie.hasPicture()) {
    if (_encodingError.empty() && whole)
      _report->say(PhDiagnostic::info("Nothing recorded: no picture came."));
    else
      _report->say(PhDiagnostic::error(
          "Nothing recorded: " +
          (_encodingError.empty() ? _movie.error() : _encodingError) + "."));
    return;
  }
  _report->wrote(PhFilePath::shorten(PhFilePath::toUtf8(_movie.path())));
  const std::string text = std::format("Wrote {}. {}", file, summary());
  if (!whole) {
    PH_LOG_ERROR("PhantomStreaming: the end of {} is missing: {}", file,
                 _movie.error());
    _report->say(PhDiagnostic::error(
        std::format("{} The end is missing: {}.", text, _movie.error())));
  } else if (missedFrames() > 0 || !_encodingError.empty()) {
    _report->say(PhDiagnostic::warning(text));
  } else {
    _report->say(PhDiagnostic::ok(text));
  }
}

std::optional<double> PhMovieFileOutputTarget::frameTime(double seconds,
                                                         double frameRate) {
  // On the movie's frames, not when each happened to be read back: an editor
  // expects a steady rate, and a few milliseconds' jitter is not one.
  if (frameRate <= 0.0)
    return seconds;
  const auto frame = frameAt(seconds, frameRate, _lastFrame);
  if (!frame)
    return std::nullopt;
  _lastFrame = *frame;
  return static_cast<double>(*frame) / frameRate;
}

void PhMovieFileOutputTarget::encodingFailed(const std::string &why) {
  if (std::exchange(_encodingError, "the encoder failed: " + why).empty())
    PH_LOG_ERROR("PhantomStreaming: recording '{}': {}", _assetName,
                 _encodingError);
  reportProgress();
}

void PhMovieFileOutputTarget::frameLeftOut() { reportProgress(); }

void PhMovieFileOutputTarget::progressed() { reportProgress(); }

std::string PhMovieFileOutputTarget::summary() const {
  std::string text = std::format("{}, {}.", durationText(_movie.duration()),
                                 sizeText(_movie.written()));
  if (const uint64_t dropped = missedFrames())
    text += std::format(" {} frames were dropped: this machine did not keep "
                        "up.",
                        dropped);
  if (!_encodingError.empty())
    text += " Frames are missing: " + _encodingError + ".";
  if (outputColor() != PhOutputColor::Sdr && !settings().color.isHdr())
    text += " In SDR: this machine has no encoder for HDR.";
  return text;
}

void PhMovieFileOutputTarget::reportProgress() {
  if (_stopped)
    return;
  if (const std::string error = _movie.error(); !error.empty()) {
    _stopped = true;
    PH_LOG_ERROR("PhantomStreaming: recording '{}' stopped: {}", _assetName,
                 error);
    _report->say(PhDiagnostic::error(
        std::format("Stopped recording: {}. {}", error, summary())));
    return;
  }
  const auto time = std::chrono::steady_clock::now();
  if (time - _lastReport < kBetweenReports)
    return;
  _lastReport = time;
  const std::string text = "Recording: " + summary();
  if (!_movie.hasPicture() && !_encodingError.empty())
    _report->say(PhDiagnostic::error("Cannot record: " + _encodingError + "."));
  else if (missedFrames() > 0 || !_encodingError.empty())
    _report->say(PhDiagnostic::warning(text));
  else
    _report->say(PhDiagnostic::ok(text));
}
