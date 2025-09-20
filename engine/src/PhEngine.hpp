#pragma once

#include "PhClass.hpp"

class PhEngine : public PhClass {
  PH_SINGLETON_CLASS(PhEngine, PhClass)
public:
  PH_METHOD(void, initialize)
  PH_METHOD(void, finalize)

private:
  PhEngine() = default;
};
