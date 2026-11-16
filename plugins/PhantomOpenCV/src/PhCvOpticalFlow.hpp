#pragma once

#include <cv/PhOpticalFlowProvider.hpp>

#include <memory>

inline constexpr const char *kPhCvFlowProvider = "opencv";

// OpenCV's ways of finding optical flow (the video module):
//   OpenCV DIS           dense, Dense Inverse Search (Kroeger et al., 2016):
//                        quick enough for live video on a CPU
//   OpenCV Farneback     dense, polynomial expansion (Farneback, 2003):
//                        smoother, slower
//   OpenCV Lucas-Kanade  points, pyramidal (Bouguet's): each point by the
//                        picture around it
std::shared_ptr<PhOpticalFlowProvider> phCreateCvFlowProvider();
