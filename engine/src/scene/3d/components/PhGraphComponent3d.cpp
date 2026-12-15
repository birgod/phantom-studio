#include "scene/3d/components/PhGraphComponent3d.hpp"

PhGraphComponent3d::PhGraphComponent3d() { setName("Graph"); }
PhGraphComponent3d::~PhGraphComponent3d() = default;

PH_REGISTRATION {
  PhType<PhGraphComponent3d> type("GraphComponent3d");
  type.module("Scene3d").constructor<>().base_class<PhComponent3d>();
  phRegisterGraphHost(type);
}
