#include "scene/2d/components/PhTimelineComponent2d.hpp"

PhTimelineComponent2d::PhTimelineComponent2d() = default;
PhTimelineComponent2d::~PhTimelineComponent2d() = default;

PH_REGISTRATION {
  PhType<PhTimelineComponent2d> type("TimelineComponent2d");
  type.module("Scene2d").constructor<>().base<PhComponent2d>().typeMeta(
      PhMeta::PresetCategory, "2D");
  phRegisterTimelineHost(type);
}
