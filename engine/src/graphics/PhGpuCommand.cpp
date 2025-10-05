#include "PhGpuCommand.hpp"

struct PhGpuCommand::Impl {
  Type type = Type::Deferred;
  std::function<void()> executeFunc;
};

PhGpuCommand::PhGpuCommand() : _impl(std::make_unique<Impl>()) {}

PhGpuCommand::PhGpuCommand(Type type) : _impl(std::make_unique<Impl>()) {
  _impl->type = type;
}

PhGpuCommand::~PhGpuCommand() = default;

PhGpuCommand::PhGpuCommand(PhGpuCommand &&) noexcept = default;
PhGpuCommand &PhGpuCommand::operator=(PhGpuCommand &&) noexcept = default;

PhGpuCommand::Type PhGpuCommand::getType() const { return _impl->type; }

void PhGpuCommand::setType(Type type) { _impl->type = type; }

void PhGpuCommand::setExecuteFunc(std::function<void()> func) {
  _impl->executeFunc = std::move(func);
}

void PhGpuCommand::execute() {
  if (_impl->executeFunc) {
    _impl->executeFunc();
  }
}
