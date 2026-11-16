#pragma once

#include <cv/PhBoxTrackingProvider.hpp>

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
//   OpenCV DaSiamRPN  (video, dnn; dasiamrpn_model.onnx,
//                dasiamrpn_kernel_cls1.onnx, dasiamrpn_kernel_r1.onnx)
//   OpenCV MOSSE, MedianFlow, TLD, Boosting  contrib tracking's legacy API
// GOTURN went with OpenCV 5 (Caffe with it).
std::shared_ptr<PhBoxTrackingProvider> phCreateCvBoxProvider();
