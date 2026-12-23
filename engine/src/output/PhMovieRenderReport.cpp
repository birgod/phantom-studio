#include "output/PhMovieRenderReport.hpp"

#include <algorithm>
#include <charconv>
#include <format>
#include <utility>

namespace {
constexpr std::string_view kFrame = "frame ";
constexpr std::pair<PhSeverity, std::string_view> kResults[] = {
    {PhSeverity::Ok, "render ok: "},
    {PhSeverity::Warning, "render warning: "},
    {PhSeverity::Error, "render error: "},
};

bool readCount(std::string_view text, int64_t &out) {
  const char *end = text.data() + text.size();
  const auto [last, error] = std::from_chars(text.data(), end, out);
  return error == std::errc() && last == end && out >= 0;
}
} // namespace

std::string PhMovieRenderReport::line(const PhMovieRenderProgress &progress) {
  return std::format("{}{}/{}", kFrame, progress.frame, progress.frames);
}

std::string PhMovieRenderReport::line(const PhDiagnostic &result) {
  std::string_view head = kResults[0].second;
  for (const auto &[severity, text] : kResults)
    if (severity == result.severity)
      head = text;
  std::string text(head);
  text += result.message;
  std::ranges::replace(text, '\n', ' ');
  return text;
}

std::optional<PhMovieRenderProgress>
PhMovieRenderReport::readProgress(std::string_view line) {
  const size_t slash = line.find('/');
  PhMovieRenderProgress progress;
  if (!line.starts_with(kFrame) || slash == std::string_view::npos ||
      slash < kFrame.size() ||
      !readCount(line.substr(kFrame.size(), slash - kFrame.size()),
                 progress.frame) ||
      !readCount(line.substr(slash + 1), progress.frames))
    return std::nullopt;
  return progress;
}

std::optional<PhDiagnostic>
PhMovieRenderReport::readResult(std::string_view line) {
  for (const auto &[severity, head] : kResults)
    if (line.starts_with(head))
      return PhDiagnostic{severity, std::string(line.substr(head.size())), {}};
  return std::nullopt;
}
