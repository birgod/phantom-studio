#pragma once

#include "core/PhDiagnostic.hpp"
#include "output/PhMovieRender.hpp"
#include "reflection/PhApi.hpp"

#include <optional>
#include <string>
#include <string_view>

// What a render in a process of its own (PhantomRuntime --render) says as it
// goes, a line each: for a person at a terminal, and for the program that
// waits for it (PhMovieRenderServer). Everything else it prints is log.
struct PH_API PhMovieRenderReport {
  // "frame 12/600"
  static std::string line(const PhMovieRenderProgress &progress);
  // "render ok: Rendered 600 frames, ...": how it ended.
  static std::string line(const PhDiagnostic &result);

  // One of the two, or neither.
  static std::optional<PhMovieRenderProgress>
  readProgress(std::string_view line);
  static std::optional<PhDiagnostic> readResult(std::string_view line);
};
