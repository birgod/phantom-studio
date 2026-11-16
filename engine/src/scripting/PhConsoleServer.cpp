#include "scripting/PhConsoleServer.hpp"

#include "PhEngine.hpp"
#include "reflection/PhReflection.hpp"
#include "scripting/PhConsoleSession.hpp"
#include "scripting/PhScriptingServer.hpp"

#include <algorithm>
#include <mutex>
#include <unordered_map>

struct PhConsoleServer::Impl {
  mutable std::mutex mutex;
  std::unordered_map<std::string, std::shared_ptr<PhConsoleSession>> sessions;
  bool initialized = false;
};

PhConsoleServer::PhConsoleServer() : _impl(std::make_unique<Impl>()) {}

PhConsoleServer::~PhConsoleServer() = default;

bool PhConsoleServer::initialize() {
  if (_impl->initialized)
    return false;
  _impl->initialized = true;
  return true;
}

void PhConsoleServer::finalize() {
  if (!_impl->initialized && _impl->sessions.empty())
    return;
  closeAllSessions();
  _impl->initialized = false;
}

std::shared_ptr<PhConsoleSession>
PhConsoleServer::createSession(const std::string &id) {
  std::shared_ptr<PhConsoleSession> session;
  bool created = false;
  {
    std::lock_guard lock(_impl->mutex);

    if (!id.empty()) {
      auto existing = _impl->sessions.find(id);
      if (existing != _impl->sessions.end())
        return existing->second;
    }

    session = std::make_shared<PhConsoleSession>();
    if (!id.empty())
      session->setId(id);
    session->setScriptingServer(
        PhEngine::getInstance().getSubsystem<PhScriptingServer>());
    _impl->sessions[session->getId()] = session;
    created = true;
  }

  if (created)
    notifyPropertyChanged("sessions");
  return session;
}

std::shared_ptr<PhConsoleSession>
PhConsoleServer::getSession(const std::string &id) const {
  std::lock_guard lock(_impl->mutex);
  auto it = _impl->sessions.find(id);
  return it != _impl->sessions.end() ? it->second : nullptr;
}

void PhConsoleServer::closeSession(const std::string &id) {
  bool removed = false;
  {
    std::lock_guard lock(_impl->mutex);
    removed = _impl->sessions.erase(id) > 0;
  }
  if (removed)
    notifyPropertyChanged("sessions");
}

void PhConsoleServer::closeAllSessions() {
  bool removed = false;
  {
    std::lock_guard lock(_impl->mutex);
    if (!_impl->sessions.empty()) {
      _impl->sessions.clear();
      removed = true;
    }
  }
  if (removed)
    notifyPropertyChanged("sessions");
}

std::vector<std::string> PhConsoleServer::sessionIds() const {
  std::lock_guard lock(_impl->mutex);
  std::vector<std::string> ids;
  ids.reserve(_impl->sessions.size());
  for (const auto &item : _impl->sessions)
    ids.push_back(item.first);
  std::sort(ids.begin(), ids.end());
  return ids;
}

PH_REGISTRATION {
  PhType<PhConsoleServer>("ConsoleServer")
      .module("Scripting")
      .constructor<>()
      .base_class<PhSubsystem>()
      .base_class<PhObject>()
      .method("initialize", &PhConsoleServer::initialize)
      .method("finalize", &PhConsoleServer::finalize)
      .method("createSession", &PhConsoleServer::createSession)
      .params({"id"})
      .method("getSession", &PhConsoleServer::getSession)
      .params({"id"})
      .method("closeSession", &PhConsoleServer::closeSession)
      .params({"id"})
      .method("closeAllSessions", &PhConsoleServer::closeAllSessions)
      .method("sessionIds", &PhConsoleServer::sessionIds);
}
