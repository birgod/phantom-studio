#include "core/PhCallerStop.hpp"

#include <utility>

namespace {
thread_local std::stop_token current;
} // namespace

PhCallerStop::PhCallerStop(std::stop_token stop)
    : _before(std::exchange(current, std::move(stop))) {}

PhCallerStop::~PhCallerStop() { current = std::move(_before); }

std::stop_token PhCallerStop::token() { return current; }
