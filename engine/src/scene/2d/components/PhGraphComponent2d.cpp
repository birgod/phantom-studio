#include "scene/2d/components/PhGraphComponent2d.hpp"

PhGraphComponent2d::PhGraphComponent2d() { setName("Graph"); }
PhGraphComponent2d::~PhGraphComponent2d() = default;

PH_REGISTRATION {
  PhType<PhGraphComponent2d> type("GraphComponent2d");
  type.module("Scene2d").constructor<>().base_class<PhComponent2d>();
  phRegisterGraphHost(type);
}
