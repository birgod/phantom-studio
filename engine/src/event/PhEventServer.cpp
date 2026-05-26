#include "PhEventServer.hpp"
#include <algorithm>
#include <typeindex>
#include <vector>

struct PhEventServer::Impl {
  struct Subscriber {
    ListenerId id;
    std::type_index type;
    std::function<void(const PhEvent &)> callback;
  };

  std::vector<Subscriber> subscribers;
  ListenerId nextId = 1;
};

PhEventServer::PhEventServer() : _impl(std::make_unique<Impl>()) {}
PhEventServer::~PhEventServer() = default;

bool PhEventServer::initialize() { return true; }
void PhEventServer::finalize() { _impl->subscribers.clear(); }

PhEventServer::ListenerId
PhEventServer::subscribeInternal(std::type_index type,
                                 std::function<void(const PhEvent &)> callback) {
  ListenerId id = _impl->nextId++;
  _impl->subscribers.push_back({id, type, std::move(callback)});
  return id;
}

void PhEventServer::unsubscribe(ListenerId id) {
  auto &subs = _impl->subscribers;
  subs.erase(std::remove_if(subs.begin(), subs.end(),
                             [id](const Impl::Subscriber &s) {
                               return s.id == id;
                             }),
             subs.end());
}

void PhEventServer::pushEvent(PhEvent event) {
  std::type_index type = std::visit(
      [](const auto &e) { return std::type_index(typeid(e)); }, event);

  for (auto &sub : _impl->subscribers) {
    if (sub.type == type)
      sub.callback(event);
  }
}
