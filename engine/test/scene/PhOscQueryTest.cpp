// OSC Query: what another program is told of the variables, how it sets them,
// and what it hears of them. Over the network, as it would.

#include <asset/PhAssetServer.hpp>
#include <graph/nodes/variables/PhOscQueryNode.hpp>
#include <network/PhEndpoint.hpp>
#include <network/PhHttpClient.hpp>
#include <network/PhIpAddress.hpp>
#include <network/PhOsc.hpp>
#include <network/PhTcpListener.hpp>
#include <network/PhUdpSocket.hpp>
#include <network/PhWebSocket.hpp>
#include <resource/control/PhOscQueryResource.hpp>
#include <resource/control/PhVariablesResource.hpp>
#include <serialization/PhArchive.hpp>
#include <serialization/PhReflectionArchive.hpp>
#include "PhGraphAssetsTest.hpp"

#include <atomic>
#include <mutex>
#include <thread>

#include <nlohmann/json.hpp>

namespace {

using json = nlohmann::json;
using namespace std::chrono_literals;

uint16_t freeTcpPort() {
  PhTcpListener listener;
  listener.listen(PhEndpoint(PhIpAddress::loopback(), 0));
  return listener.localEndpoint().port();
}

template <class Done> bool soon(const Done &done) {
  for (int i = 0; i < 1000; ++i) {
    if (done())
      return true;
    std::this_thread::sleep_for(5ms);
  }
  return done();
}

// A program connected to hear of changes.
class Listener {
public:
  explicit Listener(uint16_t port) {
    connected = _socket.connect("ws://127.0.0.1:" + std::to_string(port) + "/");
    if (connected)
      _thread = std::jthread([this] {
        PhWebSocket::Message message;
        while (_socket.receive(message)) {
          std::lock_guard lock(_mutex);
          if (message.binary)
            phOscDecode(message.data, _heard);
          else
            _commands.push_back(json::parse(message.data));
        }
        over = true;
      });
  }
  ~Listener() {
    _socket.shutdown();
    if (_thread.joinable())
      _thread.join();
  }

  void command(const char *what, const std::string &path) {
    _socket.sendText(json{{"COMMAND", what}, {"DATA", path}}.dump());
  }
  void send(const std::string &address, std::vector<PhVariant> arguments) {
    const std::string packet = phOscEncode({address, std::move(arguments)});
    _socket.sendBinary(packet.data(), packet.size());
  }
  // The arguments last heard for the address, as one line; "" for none.
  std::string last(const std::string &address) const {
    std::lock_guard lock(_mutex);
    std::string line;
    for (const PhOscMessage &message : _heard)
      if (message.address == address)
        line = phOscFormatArguments(message.arguments);
    return line;
  }
  size_t count() const {
    std::lock_guard lock(_mutex);
    return _heard.size();
  }
  size_t commands(const char *what) const {
    std::lock_guard lock(_mutex);
    return static_cast<size_t>(std::ranges::count_if(
        _commands, [&](const json &each) { return each["COMMAND"] == what; }));
  }

  std::atomic<bool> connected{false};
  std::atomic<bool> over{false};

private:
  PhWebSocket _socket;
  mutable std::mutex _mutex;
  std::vector<PhOscMessage> _heard;
  std::vector<json> _commands;
  std::jthread _thread;
};

class PhOscQueryTest : public PhGraphAssetsTest {
protected:
  void SetUp() override {
    PhGraphAssetsTest::SetUp();
    show->setName("Main Show");
    show->setVariables({"level (number 0..1) = 0.25: of everything",
                        "count (number) = 3", "fog (bool)",
                        "scene (text) = intro", "tint (color) = [1, 0.5, 0]",
                        "aim (vec2)", "film (asset)"});
    server->setPort(port);
    server->setVariables({show});
  }
  void TearDown() override {
    if (scene.isRunning())
      scene.stop();
    while (server->isEnabled())
      server->disable();
    PhGraphAssetsTest::TearDown();
  }

  bool serves() const {
    return soon(
        [&] { return server->status().message.starts_with("Serving"); });
  }
  void serve() {
    server->enable();
    ASSERT_TRUE(serves()) << server->status().message;
  }
  PhHttpClient::Response get(const std::string &path,
                             const PhHttpClient::Headers &headers = {}) const {
    PhHttpClient client("http://127.0.0.1:" + std::to_string(port));
    client.setReadTimeout(20);
    return client.get(path, headers);
  }
  json read(const std::string &path) const {
    const auto response = get(path);
    EXPECT_EQ(response.status, 200) << path;
    return json::parse(response.body, nullptr, false);
  }
  void send(const std::string &address, std::vector<PhVariant> arguments) {
    sendPacket(phOscEncode({address, std::move(arguments)}));
  }
  void sendPacket(const std::string &packet) {
    osc.sendTo(packet.data(), packet.size(),
               PhEndpoint(PhIpAddress::loopback(), port));
  }

  uint16_t port = freeTcpPort();
  PhUdpSocket osc;
  std::shared_ptr<PhVariablesResource> show =
      std::make_shared<PhVariablesResource>();
  std::shared_ptr<PhOscQueryResource> server =
      std::make_shared<PhOscQueryResource>();
  PhGraphScene scene;
};

} // namespace

TEST_F(PhOscQueryTest, TellsWhatThereIs) {
  serve();
  const json root = read("/");
  EXPECT_EQ(root["FULL_PATH"], "/");
  const json &main = root["CONTENTS"]["Main_Show"];
  EXPECT_EQ(main["FULL_PATH"], "/Main_Show");
  EXPECT_EQ(main["CONTENTS"].size(), 7u);

  EXPECT_EQ(main["CONTENTS"]["level"],
            json::parse(R"({"FULL_PATH": "/Main_Show/level",
              "DESCRIPTION": "of everything", "ACCESS": 3, "TYPE": "f",
              "RANGE": [{"MIN": 0.0, "MAX": 1.0}], "CLIPMODE": ["both"],
              "VALUE": [0.25]})"));
  EXPECT_EQ(read("/Main_Show/level"), main["CONTENTS"]["level"]);
  EXPECT_EQ(read("/Main_Show/"), main);
  const json tint = read("/Main_Show/tint");
  EXPECT_EQ(tint["TYPE"], "ffff");
  EXPECT_EQ(tint["VALUE"], json::parse("[1.0, 0.5, 0.0, 1.0]"));
  EXPECT_EQ(tint["RANGE"].size(), 4u);
  EXPECT_EQ(tint["EXTENDED_TYPE"][3], "color.rgba.a");
  EXPECT_FALSE(tint.contains("CLIPMODE")) << "it may be brighter than white";
  EXPECT_EQ(read("/Main_Show/fog")["TYPE"], "F");
  EXPECT_EQ(read("/Main_Show/fog")["VALUE"], json::parse("[false]"));
  EXPECT_EQ(read("/Main_Show/scene")["VALUE"], json::parse(R"(["intro"])"));
  EXPECT_EQ(read("/Main_Show/film")["ACCESS"], 1);

  // One attribute, one that is not there, and none.
  EXPECT_EQ(read("/Main_Show/level?VALUE"),
            json::parse(R"({"VALUE": [0.25]})"));
  EXPECT_EQ(read("/Main_Show?TYPE"), json::object());
  EXPECT_EQ(get("/Main_Show/level?COLOUR").status, 400);
  EXPECT_EQ(get("/Main_Show/none?VALUE").status, 404);

  server->setTitle("Evening");
  ASSERT_TRUE(serves());
  json host;
  ASSERT_TRUE(soon([&] {
    host = json::parse(get("/?HOST_INFO").body, nullptr, false);
    return host.is_object() && host["NAME"] == "Evening";
  }));
  EXPECT_EQ(host["OSC_PORT"], port);
  EXPECT_EQ(host["OSC_TRANSPORT"], "UDP");
  EXPECT_EQ(host["EXTENSIONS"]["LISTEN"], true);
}

TEST_F(PhOscQueryTest, NamesAreMadeAddresses) {
  show->setName("a/b #1");
  auto same = std::make_shared<PhVariablesResource>();
  same->setName("a_b__1");
  same->setVariables({"level (number)"});
  server->setVariables({show, same});
  serve();
  const json contents = read("/")["CONTENTS"];
  ASSERT_TRUE(contents.contains("a_b__1"));
  ASSERT_TRUE(contents.contains("a_b__1_2")) << "one of them is another";
  send("/a_b__1_2/level", {PhVariant(7.0)});
  EXPECT_TRUE(soon([&] { return same->value("level").toReal() == 7.0; }));
  EXPECT_EQ(show->value("level").toReal(), 0.25);
}

TEST_F(PhOscQueryTest, MessagesSetTheVariables) {
  serve();
  const auto level = [&] { return show->value("level").toReal(); };
  send("/Main_Show/level", {PhVariant(0.5)});
  EXPECT_TRUE(soon([&] { return level() == 0.5; }));
  send("/Main_Show/level", {PhVariant(4)});
  EXPECT_TRUE(soon([&] { return level() == 1.0; })) << "in its range";
  send("/Main_Show/fog", {PhVariant(true)});
  EXPECT_TRUE(soon([&] { return show->value("fog").toBool(); }));
  send("/Main_Show/scene", {PhVariant(std::string("finale"))});
  EXPECT_TRUE(
      soon([&] { return show->value("scene").toString() == "finale"; }));
  send("/Main_Show/aim", {PhVariant(0.25), PhVariant(-1.0)});
  EXPECT_TRUE(soon([&] {
    return read("/Main_Show/aim")["VALUE"] == json::parse("[0.25, -1.0]");
  }));
  // A colour as numbers, and as OSC has it.
  send("/Main_Show/tint", {PhVariant(0.0), PhVariant(0.0), PhVariant(1.0)});
  EXPECT_TRUE(soon([&] {
    return read("/Main_Show/tint")["VALUE"] == json::parse("[0.0,0.0,1.0,1.0]");
  }));
  sendPacket(std::string("/Main_Show/tint\0,r\0\0\xFF\0\0\xFF", 24));
  EXPECT_TRUE(soon([&] {
    return read("/Main_Show/tint")["VALUE"] == json::parse("[1.0,0.0,0.0,1.0]");
  }));
  // Several at once.
  send("/*/{level,count}", {PhVariant(0.125)});
  EXPECT_TRUE(soon([&] {
    return level() == 0.125 && show->value("count").toReal() == 0.125;
  }));

  // What says nothing that one could be leaves it, and all the rest working.
  send("/Main_Show/level", {});
  send("/Main_Show/level", {PhVariant()});
  send("/Main_Show/level", {PhVariant(std::string("loud"))});
  send("/Main_Show/aim", {PhVariant(1.0)});
  send("/Main_Show/film", {PhVariant(std::string("x"))});
  send("/Main_Show/none", {PhVariant(1.0)});
  sendPacket("no OSC at all");
  send("/Main_Show/count", {PhVariant(9)});
  EXPECT_TRUE(soon([&] { return show->value("count").toReal() == 9.0; }));
  EXPECT_EQ(level(), 0.125);
  EXPECT_EQ(show->value("film").toString(), "");

  server->setWritable(false);
  EXPECT_EQ(read("/Main_Show/count")["ACCESS"], 1);
  send("/Main_Show/count", {PhVariant(1)});
  std::this_thread::sleep_for(100ms);
  EXPECT_EQ(show->value("count").toReal(), 9.0);
}

TEST_F(PhOscQueryTest, WhoListensHearsOfChanges) {
  serve();
  Listener one(port);
  Listener other(port);
  ASSERT_TRUE(one.connected && other.connected);
  EXPECT_TRUE(soon([&] { return server->clients() == 2; }));
  one.command("LISTEN", "/Main_Show/level");
  one.command("LISTEN", "/Main_Show/scene");
  other.command("LISTEN", "/Main_Show/level");
  EXPECT_TRUE(soon([&] { return one.last("/Main_Show/level") == "0.25"; }))
      << "what it is to begin with";
  EXPECT_TRUE(soon([&] { return one.last("/Main_Show/scene") == "intro"; }));
  show->setValue("level", PhVariant(0.5));
  show->setValue("count", PhVariant(1.0));
  EXPECT_TRUE(soon([&] {
    return one.last("/Main_Show/level") == "0.5" &&
           other.last("/Main_Show/level") == "0.5";
  }));
  EXPECT_EQ(one.last("/Main_Show/count"), "") << "nobody asked";

  // Who sets one is not told what it said, and others are.
  const size_t heard = one.count();
  one.send("/Main_Show/level", {PhVariant(0.75)});
  EXPECT_TRUE(soon([&] { return other.last("/Main_Show/level") == "0.75"; }));
  std::this_thread::sleep_for(100ms);
  EXPECT_EQ(one.count(), heard);

  // A fade is heard on its way and where it ends.
  show->fadeTo("level", PhVariant(0.0), 0.3);
  EXPECT_TRUE(soon([&] { return other.last("/Main_Show/level") == "0"; }));
  EXPECT_GT(one.count(), heard + 3);

  other.command("IGNORE", "/Main_Show/level");
  // Heard in the order it is said: once this is, that was.
  other.command("LISTEN", "/Main_Show/fog");
  EXPECT_TRUE(soon([&] { return other.last("/Main_Show/fog") != ""; }));
  const size_t ignored = other.count();
  show->setValue("level", PhVariant(1.0));
  EXPECT_TRUE(soon([&] { return one.last("/Main_Show/level") == "1"; }));
  std::this_thread::sleep_for(50ms);
  EXPECT_EQ(other.count(), ignored);
}

TEST_F(PhOscQueryTest, IsToldToLookAgainWhenThereAreOthers) {
  serve();
  Listener listener(port);
  listener.command("LISTEN", "/Main_Show/fog");
  ASSERT_TRUE(soon([&] { return listener.last("/Main_Show/fog") != ""; }));
  show->setValue("fog", PhVariant(true));
  EXPECT_TRUE(soon([&] { return listener.last("/Main_Show/fog") == "true"; }));
  EXPECT_EQ(listener.commands("PATH_CHANGED"), 0u) << "only another value";
  show->setVariables({"level (number 0..2)"});
  EXPECT_TRUE(soon([&] { return listener.commands("PATH_CHANGED") == 1; }));
  show->setName("Night");
  EXPECT_TRUE(soon([&] { return listener.commands("PATH_CHANGED") == 2; }));
  server->setWritable(false);
  EXPECT_TRUE(soon([&] { return listener.commands("PATH_CHANGED") == 3; }));
  // Nonsense closes nothing.
  listener.command("DANCE", "/");
  listener.command("LISTEN", "/none");
  listener.command("LISTEN", "/Night/level");
  EXPECT_TRUE(soon([&] { return listener.last("/Night/level") != ""; }));
}

TEST_F(PhOscQueryTest, APageOfAnotherSiteGetsNothing) {
  serve();
  EXPECT_EQ(get("/", {{"Origin", "http://example.com"}}).status, 403);
  EXPECT_EQ(get("/", {{"Host", "example.com"}}).status, 403);
  const std::string url = "ws://127.0.0.1:" + std::to_string(port) + "/";
  EXPECT_FALSE(PhWebSocket().connect(url, {{"Origin", "http://example.com"}}));
  EXPECT_TRUE(PhWebSocket().connect(
      url, {{"Origin", "http://127.0.0.1:" + std::to_string(port)}}));
}

TEST_F(PhOscQueryTest, IsServedWhileAGraphWithItsNodePlays) {
  auto *node = add<PhOscQueryNode>(scene);
  ASSERT_NE(node, nullptr);
  const auto said = [&](const char *pin) {
    return node->findOutput(pin)->value();
  };
  scene.start();
  scene.update(0.016f);
  EXPECT_NE(said("error").toString(), "");
  scene.stop();
  node->setServer(server);
  EXPECT_FALSE(server->isEnabled()) << "an open scene that stands still";
  scene.start();
  ASSERT_TRUE(serves()) << server->status().message;
  {
    Listener listener(port);
    ASSERT_TRUE(listener.connected);
    EXPECT_TRUE(soon([&] {
      scene.update(0.016f);
      return said("clients").toReal() == 1.0;
    }));
    EXPECT_EQ(said("error").toString(), "");
    scene.stop();
    EXPECT_TRUE(soon([&] { return listener.over.load(); }));
  }
  EXPECT_TRUE(soon([&] { return !server->isEnabled(); }));
  EXPECT_TRUE(soon([&] { return get("/").status == 0; }));
}

TEST_F(PhOscQueryTest, ItsSettingsAreSaved) {
  server->setWritable(false);
  server->setTitle("Evening");
  server->setAddress("0.0.0.0");
  server->setAdvertise(false);
  auto *type = PhTypeRegistry::getType<PhOscQueryResource>();
  const PhArchive file = PhReflectionArchive::save(server.get(), type);
  PhOscQueryResource read;
  ASSERT_TRUE(PhReflectionArchive::load(&read, type, file));
  EXPECT_FALSE(read.writable());
  EXPECT_EQ(read.title(), "Evening");
  EXPECT_EQ(read.address(), "0.0.0.0");
  EXPECT_EQ(read.port(), port);
  EXPECT_FALSE(read.advertise());
  EXPECT_EQ(read.url(), "http://localhost:" + std::to_string(port));
}