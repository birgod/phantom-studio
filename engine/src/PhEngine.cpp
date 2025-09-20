#include "PhEngine.hpp"
#include <iostream>

void PhEngine::initialize() { std::cout << "Initializing..." << std::endl; }

void PhEngine::finalize() { std::cout << "Finalizing..." << std::endl; }

PH_REGISTER_SINGLETON(PhEngine)
