#include "network/PhJsonRpcPeer.hpp"
#include "network/PhMemoryTransport.hpp"
#include "network/PhStdioTransport.hpp"

#include <chrono>
#include <future>

#include <gtest/gtest.h>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#else
#include <unistd.h>
#endif

using Json = PhJsonRpcPeer::Json;

namespace {

// Wires two JSON-RPC peers together over an in-memory transport pair.
struct PeerPair {
  std::unique_ptr<PhJsonRpcPeer> a;
  std::unique_ptr<PhJsonRpcPeer> b;

  PeerPair() {
    auto [ta, tb] = PhMemoryTransport::createPair();
    a = std::make_unique<PhJsonRpcPeer>(std::move(ta));
    b = std::make_unique<PhJsonRpcPeer>(std::move(tb));
  }
};

} // namespace

TEST(PhJsonRpc, CallReturnsResult) {
  PeerPair peers;
  peers.b->setMethod("add", [](const Json &params) -> Json {
    return params["a"].as<int>() + params["b"].as<int>();
  });
  peers.a->start();
  peers.b->start();

  auto res = peers.a->call("add", Json::object({{"a", 2}, {"b", 3}}));
  ASSERT_TRUE(res.ok);
  EXPECT_EQ(res.result.as<int>(), 5);
}

TEST(PhJsonRpc, MethodNotFound) {
  PeerPair peers;
  peers.a->start();
  peers.b->start();

  auto res = peers.a->call("nope", {});
  EXPECT_FALSE(res.ok);
  EXPECT_EQ(res.errorCode, PhJsonRpcPeer::kMethodNotFound);
}

TEST(PhJsonRpc, HandlerErrorPropagates) {
  PeerPair peers;
  peers.b->setMethod("boom", [](const Json &) -> Json {
    throw PhJsonRpcPeer::Error{PhJsonRpcPeer::kInvalidParams, "bad params", {}};
  });
  peers.a->start();
  peers.b->start();

  auto res = peers.a->call("boom", {});
  EXPECT_FALSE(res.ok);
  EXPECT_EQ(res.errorCode, PhJsonRpcPeer::kInvalidParams);
  EXPECT_EQ(res.errorMessage, "bad params");
}

TEST(PhJsonRpc, NotificationDelivered) {
  PeerPair peers;
  std::promise<std::string> received;
  auto future = received.get_future();
  peers.b->setNotification("log", [&](const Json &params) {
    received.set_value(params["msg"].asString());
  });
  peers.a->start();
  peers.b->start();

  peers.a->notify("log", Json::object({{"msg", "hello"}}));
  ASSERT_EQ(future.wait_for(std::chrono::seconds(2)),
            std::future_status::ready);
  EXPECT_EQ(future.get(), "hello");
}

TEST(PhJsonRpc, CallTimesOut) {
  PeerPair peers;
  // b registers nothing and never responds to this method... actually an
  // unknown method returns MethodNotFound, so emulate a hang by not starting b.
  peers.a->start();
  auto res = peers.a->call("whatever", {}, 100);
  EXPECT_FALSE(res.ok);
  EXPECT_EQ(res.errorCode, PhJsonRpcPeer::kTimeout);
}

TEST(PhStdioTransport, FramesMessages) {
  int fds[2];
#ifdef _WIN32
  ASSERT_EQ(_pipe(fds, 4096, _O_BINARY), 0);
#else
  ASSERT_EQ(pipe(fds), 0);
#endif

  PhStdioTransport transport(fds[0], fds[1]);
  ASSERT_TRUE(transport.send("{\"a\":1}"));
  ASSERT_TRUE(transport.send("{\"b\":2}"));

  std::string msg;
  ASSERT_TRUE(transport.receive(msg));
  EXPECT_EQ(msg, "{\"a\":1}");
  ASSERT_TRUE(transport.receive(msg));
  EXPECT_EQ(msg, "{\"b\":2}");
}
