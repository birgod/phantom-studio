#pragma once

#include "ml/PhMlTypes.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

class PhImage;
class PhMlSession;

// Matting: how much of each pixel is the person (alpha), from a model that
// was taught to tell -- the mainstream kinds, as ONNX files:
//
//   Robust Video Matting (RVM)   live video; carries a memory from frame to
//                                frame, and gives the person's colour without
//                                the background's spill
//   MODNet                       one picture at a time, any size
//   BiRefNet (lite / matting /   one picture at a time, 1024 pixels square;
//   portrait / HR)               the finest edges, seconds on a CPU
//   MediaPipe selfie segmenter   tiny and quick, soft edges
//
// What a model is, is read from its inputs and outputs (phMattingModelOf); no
// model is named in code. Nothing here knows an asset or a camera.

// How a model wants the picture's values, each first read as 0..1 RGB.
enum class PhMattingValues : uint8_t {
  Auto,     // as phMattingModelOf reads the model
  Unit,     // as they are: RVM, MediaPipe's selfie segmenter
  Centered, // (v - 0.5) / 0.5: MODNet
  ImageNet, // (v - ImageNet's mean) / its deviation: BiRefNet
};

// What a model is.
struct PH_API PhMattingModel {
  // RVM: src, r1i..r4i and downsample_ratio in; fgr, pha and r1o..r4o out.
  bool recurrent = false;
  std::string picture; // the picture's input
  bool nhwc = false;   // [1, H, W, 3] rather than [1, 3, H, W]
  // The size the model takes, or 0 for any.
  int width = 0, height = 0;
  PhMattingValues values = PhMattingValues::Unit;
  std::string alpha;      // the output of the alpha
  std::string foreground; // RVM's colour, or empty
  // Why it is not a matting model; empty when it is.
  std::string error;

  bool valid() const { return error.empty(); }
  // For a status line: "Robust Video Matting", "a 1024x1024 model" ...
  std::string describe() const;
};

PH_API PhMattingModel
phMattingModelOf(const std::vector<PhTensorSpec> &inputs,
                 const std::vector<PhTensorSpec> &outputs);

struct PhMattingSettings {
  // The shorter side of the picture the model looks at, in pixels; 0 is the
  // model's own (RVM 288, others 512). A model of a fixed size takes that.
  int resolution = 0;
  PhMattingValues values = PhMattingValues::Auto;
  // As a keyer's: alpha below clipBlack is none, above clipWhite whole.
  float clipBlack = 0.0f;
  float clipWhite = 1.0f;
  // Take the background's colour out of the edges (models that do not give
  // the colour themselves; RVM does).
  bool decontaminate = true;
};

struct PhMatte {
  std::shared_ptr<PhImage> alpha;      // R8, the picture's size
  std::shared_ptr<PhImage> foreground; // RGB8, the picture's size; or null
};

// Where a picture is looked at: the size of the tensor made of it, and for RVM
// the share of that at which the model sees it (downsample_ratio).
struct PhMattingInputSize {
  int width = 0, height = 0;
  float downsample = 1.0f;
};
PH_API PhMattingInputSize phMattingInputSize(const PhMattingModel &model,
                                             const PhMattingSettings &settings,
                                             int pictureWidth,
                                             int pictureHeight);

// The picture as the model's input: resampled to width x height (averaged over
// each input pixel when smaller, so a finer picture does not shimmer), as
// values, laid out as the model has it.
PH_API std::shared_ptr<PhTensor> phMattingInput(const PhImage &picture,
                                                int width, int height,
                                                bool nhwc,
                                                PhMattingValues values);

// A model's alpha ([1, 1, h, w], [1, h, w, 1] or [1, h, w]) to an R8 picture of
// width x height: through a sigmoid first if it gives logits, then clipped.
PH_API std::shared_ptr<PhImage> phMatteFromTensor(const PhTensor &alpha,
                                                  int width, int height,
                                                  bool logits, float clipBlack,
                                                  float clipWhite);

// The person's colour where the edges let the background through: Forte and
// Pitie's blur fusion ("Approximate Fast Foreground Colour Estimation", 2021),
// as BiRefNet refines its cutouts. RGB8 of the picture's size.
PH_API std::shared_ptr<PhImage> phEstimateForeground(const PhImage &picture,
                                                     const PhImage &alpha);

// The picture cut out: RGBA8, straight alpha, the colour the matte's
// foreground if it has one.
PH_API std::shared_ptr<PhImage> phCutout(const PhImage &picture,
                                         const PhMatte &matte);

// One model run over pictures, one after another. A recurrent model's memory
// is carried from each to the next, and forgotten when the picture's size
// changes or on reset() (a cut). Not to be run from two threads at once.
class PH_API PhMatting {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  explicit PhMatting(std::unique_ptr<PhMlSession> session);
  ~PhMatting();

  const PhMattingModel &model() const;
  bool run(const PhImage &picture, const PhMattingSettings &settings,
           PhMatte &matte, std::string &error);
  void reset();
  // The model's own time on the last picture, in milliseconds.
  float modelMilliseconds() const;
};
