#pragma once

#include <kinematics/PhKinematicsProvider.hpp>

#include <memory>

inline constexpr const char *kPhPinocchioProvider = "pinocchio";

// Inverse kinematics on Pinocchio's model of the tree: its forward kinematics
// and joint Jacobians, the same damped least squares as the engine's own
// ("dls") over them -- the joints' limits, cones and twists, their weights,
// the seed first. Each solver builds a pinocchio::Model of its tree once.
std::shared_ptr<PhKinematicsProvider> phCreatePinocchioKinematicsProvider();
