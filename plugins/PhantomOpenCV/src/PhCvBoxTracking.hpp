#pragma once

#include <PhBoxTrackingProvider.hpp>
#include <memory>

inline constexpr const char *kPhCvBoxProvider = "opencv";

// OpenCV's ways of following a box:
//   OpenCV CSRT  discriminative correlation filter with channel and spatial
//                reliability (contrib tracking): sure, slower
//   OpenCV KCF   kernelized correlation filters (contrib tracking): quick,
//                loses a thing that turns or grows much
//   OpenCV MIL   multiple instance learning (video): steady, never says lost
//   OpenCV ViT   a vision transformer (video, dnn; opencv_zoo's
//                object_tracking_vittrack_*.onnx): sure, says how sure
//   OpenCV Nano  NanoTrack (video, dnn; nanotrack_backbone_sim.onnx and
//                nanotrack_head_sim.onnx): quickest of the networks
// GOTURN went with OpenCV 5 (Caffe with it); DaSiamRPN, three models and
// older than ViT and Nano, is left out.
std::shared_ptr<PhBoxTrackingProvider> phCreateCvBoxProvider();
