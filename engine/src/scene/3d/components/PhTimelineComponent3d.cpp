#include "scene/3d/components/PhTimelineComponent3d.hpp"

PhTimelineComponent3d::PhTimelineComponent3d() = default;
PhTimelineComponent3d::~PhTimelineComponent3d() = default;

PH_REGISTRATION {
  PhType<PhTimelineComponent3d> type("TimelineComponent3d");
  type.module("Scene3d").constructor<>().base<PhComponent3d>().typeMeta(
      PhMeta::PresetCategory, "3D");
  phRegisterTimelineHost(type);
}
