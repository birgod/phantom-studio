#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhSignal.hpp"
#include "core/PhSubsystem.hpp"
#include "output/PhMovieRender.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

enum class PhMovieRenderState : uint8_t {
  Waiting, // for those asked for before it
  Rendering,
  Done,
  Stopped, // by stop(): the file holds the frames up to there
  Failed,
};

// A render asked for, and how far it is.
struct PH_API PhMovieRenderJob {
  uint64_t id = 0;
  PhMovieRenderSettings settings;
  PhMovieRenderState state = PhMovieRenderState::Waiting;
  // Written so far, of how many; 0 of 0 until the first is.
  int64_t frame = 0;
  int64_t frames = 0;
  // Of variations the movies that are over, of how many; 0 of 1 for a movie
  // alone. The frames above are then of all of them.
  int movie = 0;
  int movies = 1;
  // How it ended. An Ok or a warning has a whole file.
  PhDiagnostic result;

  bool isOver() const {
    return state != PhMovieRenderState::Waiting &&
           state != PhMovieRenderState::Rendering;
  }
};

// A canvas or camera a scene can be rendered through.
struct PH_API PhMovieRenderView {
  std::string id;
  std::string name;
  int width = 0;
  int height = 0;
};

// What PhMovieRenderServer tells, on the main thread.
struct PH_API PhMovieRenderChangedEvent {
  uint64_t jobId = 0;
};

// Renders the open project's scenes into movies while it stays open for work:
// each render is a PhantomRuntime of its own (--render), one after another.
//
// One with variations (PhVariationSettings) is as many of them, as many at the
// same time as it says, into a folder of its own (PhVariationFiles) with a
// table of what each was rendered with and a picture of all. Where the first
// of them fails there is no use in the others, and they are left out.
//
// ⚠️ That process reads the project's files: what is not saved is not in the
// movie.
class PH_API PhMovieRenderServer : public PhSubsystem {
public:
  PhMovieRenderServer();
  ~PhMovieRenderServer() override;

  PhMovieRenderServer(const PhMovieRenderServer &) = delete;
  PhMovieRenderServer &operator=(const PhMovieRenderServer &) = delete;

  bool initialize() override;
  // Stops what is being rendered, and waits for its file to be closed.
  void finalize() override;

  // What to render an open scene with, to change and hand to render(): it and
  // the scenes whose pictures it shows, for as long as its longest timeline,
  // into the project's renders folder.
  PhMovieRenderSettings settingsFor(const std::string &sceneAsset) const;
  // The canvases or cameras of an open scene; of a Scene Flow one without an
  // id, what it has on.
  std::vector<PhMovieRenderView> views(const std::string &sceneAsset) const;

  // Always a job, even one that failed at once. Without scenes, those the
  // project opens at launch; a relative file is in the project's folder.
  uint64_t render(const PhMovieRenderSettings &settings);
  void stop(uint64_t jobId);
  // Every one asked for since the program started, in that order.
  std::vector<PhMovieRenderJob> jobs() const;
  // An id of 0 for none such.
  PhMovieRenderJob findJob(uint64_t jobId) const;
  bool isRendering() const;

  PhSignal<PhMovieRenderChangedEvent> &changed();

  // The program that renders, PhantomRuntime unless a test says otherwise.
  void setProgram(std::string program);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
