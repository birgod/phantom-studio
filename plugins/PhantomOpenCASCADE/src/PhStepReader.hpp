#pragma once

#include "codec/3d/Ph3dCodec.hpp"

#include <string>

// How a STEP file is read, and what of it a cached result depends on.
struct PhStepOptions {
  // STEP does not say which way is up. CAD means Z.
  bool zUp = true;
  // Largest distance, in metres, a triangle may stray from its surface. 0 goes
  // by each part's size: a thousandth of its diagonal, within reason.
  double maxError = 0.0;
};

// STEP to triangles through Open CASCADE.
//
// Its reader keeps state shared by the whole process, so one file is read at a
// time; the meshing of a file uses every core. How far it is shows as a
// PhActivity. Ends early, as a failure, when the engine quits.
class PhStepReader {
public:
  // `path` is a real path, `bytes` what is in it. `isWhole` becomes false when
  // the result also depends on other files (an assembly that keeps its parts in
  // files of their own). False with the reason in `error`.
  static bool read(const std::string &path, const std::string &bytes,
                   const PhStepOptions &options, Ph3dDecodeResult &out,
                   bool &isWhole, std::string &error);

  // Before the module is unmapped: ends the read under way and refuses those to
  // come, then ends Open CASCADE's worker threads, which run its code.
  static void stop();
  // Reads again, after a stop().
  static void start();
};
