#pragma once

#include "cv/PhOpticalFlowProvider.hpp"
#include "ml/PhMlTypes.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <vector>

class PhMlSession;

// Optical flow from a network, as an ONNX file: RAFT and its kind (RAFT-small,
// NeuFlow, ...). What a model is, is read from its inputs and outputs: two
// pictures in ([1, 3, H, W] or [1, H, W, 3], float), the flow out
// ([1, 2, H, W] or [1, H, W, 2], in the input's pixels). A model of any size
// is given the pictures at the size they come, rounded to a multiple of 8
// (RAFT's); a model of a fixed size, at that size, and its flow brought back.
struct PH_API PhFlowModel {
  std::string first, second; // the pictures' inputs, in order
  bool nhwc = false;
  int width = 0, height = 0; // 0 for any
  std::string flow;          // the flow's output
  bool flowNhwc = false;
  // Why it is not a flow model; empty when it is.
  std::string error;

  bool valid() const { return error.empty(); }
  // For a status line: "a flow model of any size", "a 640x480 flow model".
  std::string describe() const;
};

PH_API PhFlowModel phFlowModelOf(const std::vector<PhTensorSpec> &inputs,
                                 const std::vector<PhTensorSpec> &outputs);

// A dense step running a model's session.
PH_API std::unique_ptr<PhDenseFlowStep>
phCreateModelFlowStep(std::unique_ptr<PhMlSession> session,
                      PhFlowModelValues values, std::string &error);

inline constexpr const char *kPhModelFlowProvider = "onnx";
inline constexpr const char *kPhModelFlowMethod = "ONNX Model";

// The engine's own provider: kPhModelFlowMethod, a model asset (.onnx) run by
// the ML backends.
PH_API std::shared_ptr<PhOpticalFlowProvider> phCreateModelFlowProvider();
