#include "PhSceneAsset.hpp"
#include <fstream>
#include <iostream>
#include <sstream>

struct PhSceneAsset::Impl {
  std::string data;
};

PhSceneAsset::PhSceneAsset() : _impl(std::make_unique<Impl>()) {}
PhSceneAsset::~PhSceneAsset() = default;

const std::string &PhSceneAsset::getData() const { return _impl->data; }

void PhSceneAsset::setData(std::string data) {
  _impl->data = std::move(data);
  markDirty();
}

bool PhSceneAsset::loadFromFile(const std::string &path) {
  std::ifstream file(path);
  if (!file.is_open()) {
    std::cerr << "PhSceneAsset: failed to open '" << path << "'" << std::endl;
    return false;
  }

  std::ostringstream ss;
  ss << file.rdbuf();
  _impl->data = ss.str();
  clearDirty();
  return true;
}

bool PhSceneAsset::saveToFile(const std::string &path) const {
  std::ofstream file(path);
  if (!file.is_open()) {
    std::cerr << "PhSceneAsset: failed to write '" << path << "'" << std::endl;
    return false;
  }

  file << _impl->data;
  return file.good();
}

void PhSceneAsset::enabled() {}
void PhSceneAsset::disabled() {}
