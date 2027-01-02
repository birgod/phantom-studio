#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhFrameRate.hpp"
#include "output/PhVariations.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhOutputColor.hpp"
#include "render/PhShotRenderer.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

// What to render into a file, and how.
struct PhMovieRenderSettings {
  // The scenes to run (asset paths). The picture is of one of them; the others
  // are there for what it shows of them. A Scene Flow among them has its own
  // open, play and stop, as in the show: a state that is asked for is on in
  // that very frame, however long it takes to be read. A scene of its states
  // that is named as well is there from the beginning, and still plays as the
  // flow says.
  std::vector<std::string> scenes;
  // Which canvas (a composite) or camera (3D, 2D) of theirs, by name or id.
  // Empty: the first canvas, or with none the first scene's camera; of a Scene
  // Flow the canvas with a Program layer, or one made for what it has on.
  std::string view;
  // Its extension says what is written (PhMovieCodecs).
  std::string file;
  // 0 for the view's own.
  int width = 0;
  int height = 0;
  // Unset: the scene's.
  std::optional<PhFrameRatio> frameRate;
  // The part of the show written, in seconds since it started. What comes
  // before it is played but not drawn: a show has no other way to get there.
  double start = 0.0;
  double duration = 0.0;
  int bitrate = 0; // 0: suits the size and rate
  // The signal of a movie that carries one; .exr holds light whatever this
  // says.
  PhOutputColor color = PhOutputColor::Sdr;
  // Keep what shows nothing see-through: where a camera sees nothing, or a
  // canvas whose background is. Without, that is black, or the 3D scene's
  // clear colour.
  bool alpha = false;
  // What the picture holds besides its colours, in a file that takes it
  // (PhMoviePasses): which thing is where, by the names of nodes and layers.
  // Of a 3D camera also how far things are, how they move and which way they
  // face. A canvas's are of its layers before its own effects.
  bool passes = false;
  // How many pictures each frame is the mean of. More take as many times as
  // long; what moves is then blurred as it is by a shutter, whatever it is, and
  // the edges a 3D camera sees are smooth. Everything is stepped as often, so
  // a simulation goes a little differently for each number.
  int samples = 1;
  static constexpr int MostSamples = 256;
  // How long that shutter is open from the frame's moment on, in degrees of a
  // frame: 360 is all of it, at 0 all of them are of that moment.
  double shutterAngle = 180.0;
  // What draws the pictures of 3D cameras, by its name (PhShotRenderer-
  // Provider). Empty: the engine, as they are seen live. What a picture holds
  // besides is the engine's with any.
  std::string renderer;
  PhShotQuality quality; // of that one's
  // What is other than in the project's files, a line each (PhNamedValue):
  // "Lamp.intensity = 3". Set before anything plays.
  std::vector<std::string> values;
  // The same show over and over with other values, a movie for each
  // (PhMovieRenderServer). phRenderMovie() renders one and leaves this alone.
  PhVariationSettings variations;
  // Beside the movie, where each thing is in each picture (PhThingBoxes): what
  // a program is taught to find things with.
  bool boxes = false;
  // A .png to write of the frame in the middle. Empty: none.
  std::string still;
  // The longest one frame waits for what it shows.
  std::chrono::milliseconds patience{30'000};
};

struct PhMovieRenderProgress {
  int64_t frame = 0; // written so far
  int64_t frames = 0;
};

// Renders a show into a movie, one frame after another: every frame is made,
// and is of exactly its moment, however long it takes. Shorter or longer than
// real time, as this machine can.
//
// It drives the show's clock (PhShowClock) from here to the end of the process:
// call it once, in a process of its own (PhantomRuntime --render), on the main
// thread, with scenes that have no threads (PhEngineConfig::sceneThreads) and
// before anything has played.
//
// Ok when the file is written, a warning when something is not in it as it
// should be, an error when there is no whole file. `progress` is told after
// each frame and answers false to stop there; the file then ends with it.
PH_API PhDiagnostic phRenderMovie(
    const PhMovieRenderSettings &settings,
    const std::function<bool(const PhMovieRenderProgress &)> &progress = {});
