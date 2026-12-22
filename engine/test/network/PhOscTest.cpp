#include "network/PhOsc.hpp"

#include "graph/PhGraphPort.hpp"
#include "graph/nodes/network/PhOscReceiveNode.hpp"
#include "graph/nodes/network/PhOscSendNode.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhNetworkServer.hpp"
#include "network/PhUdpSocket.hpp"

#include <chrono>
#include <thread>

#include <gtest/gtest.h>

namespace {

std::string bytes(std::initializer_list<int> values) {
  std::string out;
  for (int v : values)
    out.push_back(static_cast<char>(v));
  return out;
}

uint16_t freeUdpPort() {
  PhUdpSocket socket;
  socket.bind(PhEndpoint(PhIpAddress::loopback(), 0));
  return socket.localEndpoint().port();
}

void sendTo(uint16_t port, const std::string &packet) {
  PhUdpSocket socket;
  socket.open();
  socket.sendTo(packet.data(), packet.size(),
                PhEndpoint(PhIpAddress::loopback(), port));
}

} // namespace

// The worked example of the OSC 1.0 specification, byte for byte.
TEST(PhOsc, EncodesTheSpecificationsExample) {
  PhOscMessage message{"/oscillator/4/frequency", {PhVariant(440.0f)}};
  EXPECT_EQ(phOscEncode(message),
            std::string("/oscillator/4/frequency\0,f\0\0", 28) +
                bytes({0x43, 0xdc, 0x00, 0x00}));
  PhOscMessage foo{"/foo",
                   {PhVariant(int32_t{1000}), PhVariant(int32_t{-1}),
                    PhVariant("hello"), PhVariant(1.234f), PhVariant(5.678f)}};
  EXPECT_EQ(phOscEncode(foo),
            std::string("/foo\0\0\0\0,iisff\0\0", 16) +
                bytes({0x00, 0x00, 0x03, 0xe8, 0xff, 0xff, 0xff, 0xff}) +
                std::string("hello\0\0\0", 8) +
                bytes({0x3f, 0x9d, 0xf3, 0xb6, 0x40, 0xb5, 0xb2, 0x2d}));
}

TEST(PhOsc, ReadsBackEveryTypeItWrites) {
  PhOscMessage message{"/all",
                       {PhVariant(int32_t{-7}), PhVariant(int64_t{1} << 40),
                        PhVariant(0.25f), PhVariant(true), PhVariant(false),
                        PhVariant("four"), PhVariant()}};
  std::vector<PhOscMessage> back;
  std::string error;
  ASSERT_TRUE(phOscDecode(phOscEncode(message), back, &error)) << error;
  ASSERT_EQ(back.size(), 1u);
  const auto &a = back[0].arguments;
  ASSERT_EQ(a.size(), 7u);
  EXPECT_EQ(a[0].toInteger(), -7);
  EXPECT_EQ(a[1].toInteger(), int64_t{1} << 40);
  EXPECT_FLOAT_EQ(static_cast<float>(a[2].toReal()), 0.25f);
  EXPECT_TRUE(a[3].toBool());
  EXPECT_FALSE(a[4].toBool());
  EXPECT_EQ(a[5].toString(), "four");
  EXPECT_FALSE(a[6].isValid() && !a[6].isNull());

  std::vector<PhOscMessage> doubles;
  ASSERT_TRUE(
      phOscDecode(phOscEncode({"/d", {PhVariant(0.1)}}, true), doubles));
  EXPECT_DOUBLE_EQ(doubles[0].arguments[0].toReal(), 0.1);
}

TEST(PhOsc, ReadsEveryMessageOfNestedBundles) {
  const std::vector<PhOscMessage> inner = {{"/b", {PhVariant(int32_t{2})}},
                                           {"/c", {PhVariant(int32_t{3})}}};
  const std::string nested = phOscEncodeBundle(inner, 42);
  // A bundle holding a message and the bundle above.
  std::string packet =
      std::string("#bundle\0", 8) + bytes({0, 0, 0, 0, 0, 0, 0, 7});
  const std::string a = phOscEncode({"/a", {PhVariant(int32_t{1})}});
  for (const std::string *part : {&a, &nested}) {
    const uint32_t size = static_cast<uint32_t>(part->size());
    packet += bytes(
        {static_cast<int>(size >> 24), static_cast<int>(size >> 16 & 0xff),
         static_cast<int>(size >> 8 & 0xff), static_cast<int>(size & 0xff)});
    packet += *part;
  }
  std::vector<PhOscMessage> out;
  std::string error;
  ASSERT_TRUE(phOscDecode(packet, out, &error)) << error;
  ASSERT_EQ(out.size(), 3u);
  EXPECT_EQ(out[0].address, "/a");
  EXPECT_EQ(out[0].timetag, 7u);
  EXPECT_EQ(out[2].address, "/c");
  EXPECT_EQ(out[2].timetag, 42u);
}

TEST(PhOsc, SaysWhatIsWrongWithAPacket) {
  std::vector<PhOscMessage> out;
  std::string error;
  EXPECT_FALSE(phOscDecode(std::string("hello\0\0\0", 8), out, &error));
  EXPECT_NE(error.find("address"), std::string::npos) << error;
  std::string cut =
      phOscEncode({"/x", {PhVariant(int32_t{1}), PhVariant(2.0f)}});
  cut.resize(cut.size() - 4);
  EXPECT_FALSE(phOscDecode(cut, out, &error));
  EXPECT_NE(error.find("cut short"), std::string::npos) << error;
  EXPECT_FALSE(phOscDecode(std::string("/x\0\0,q\0\0", 8), out, &error));
  EXPECT_NE(error.find("'q'"), std::string::npos) << error;
  // An address with no type tags is an old message with no arguments.
  ASSERT_TRUE(phOscDecode(std::string("/old\0\0\0\0", 8), out, &error));
  EXPECT_EQ(out.back().address, "/old");
}

TEST(PhOsc, MatchesAddressPatterns) {
  EXPECT_TRUE(phOscMatch("", "/any/thing"));
  EXPECT_TRUE(phOscMatch("/fader/1", "/fader/1"));
  EXPECT_FALSE(phOscMatch("/fader/1", "/fader/10"));
  EXPECT_TRUE(phOscMatch("/fader/*", "/fader/10"));
  EXPECT_FALSE(phOscMatch("/fader/*", "/fader/1/x"));
  EXPECT_TRUE(phOscMatch("/*/x", "/left/x"));
  EXPECT_TRUE(phOscMatch("/fader/?", "/fader/3"));
  EXPECT_FALSE(phOscMatch("/fader/?", "/fader/33"));
  EXPECT_TRUE(phOscMatch("/ch[1-3]", "/ch2"));
  EXPECT_FALSE(phOscMatch("/ch[1-3]", "/ch4"));
  EXPECT_TRUE(phOscMatch("/ch[!1-3]", "/ch4"));
  EXPECT_TRUE(phOscMatch("/{left,right}/x", "/right/x"));
  EXPECT_FALSE(phOscMatch("/{left,right}/x", "/up/x"));
  EXPECT_TRUE(phOscMatch("/VMC/Ext/Bone/*", "/VMC/Ext/Bone/Pos"));
}

TEST(PhOsc, TakesAndWritesALineOfWords) {
  const auto args = phOscParseArguments(R"(1 0.5 true "two words" name -3)");
  ASSERT_EQ(args.size(), 6u);
  EXPECT_TRUE(args[0].isInteger());
  EXPECT_EQ(args[0].toInteger(), 1);
  EXPECT_TRUE(args[1].isReal());
  EXPECT_TRUE(args[2].isBool());
  EXPECT_EQ(args[3].toString(), "two words");
  EXPECT_EQ(args[4].toString(), "name");
  EXPECT_EQ(args[5].toInteger(), -3);
  EXPECT_EQ(phOscFormatArguments(args), R"(1 0.5 true "two words" name -3)");
}

TEST(PhOscNodes, ASendReachesAReceiveAndEveryMessageIsCounted) {
  PhNetworkServer server;
  ASSERT_TRUE(server.initialize());
  const uint16_t port = freeUdpPort();

  PhOscReceiveNode receive;
  receive.setNetworkServer(&server);
  receive.setPort(port);
  receive.setAddress("/fader/*");
  receive.startNode();

  PhOscSendNode send;
  send.setPort(port);
  send.setAddress("/fader/2");
  send.startNode();
  send.findInput("arguments")->setValue(PhVariant("0.75 on"));
  send.process();
  EXPECT_TRUE(send.findOutput("success")->value().toBool());
  // Not for this receive.
  sendTo(port, phOscEncode({"/other", {PhVariant(int32_t{9})}}));
  // Three in one bundle: every one of them counts.
  const std::vector<PhOscMessage> three = {{"/fader/1", {PhVariant(0.1f)}},
                                           {"/fader/1", {PhVariant(0.2f)}},
                                           {"/fader/3", {PhVariant(0.3f)}}};
  sendTo(port, phOscEncodeBundle(three));

  int64_t count = 0;
  for (int i = 0; i < 100 && count < 4; ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
    receive.process();
    count += receive.findOutput("count")->value().toInteger();
  }
  EXPECT_EQ(count, 4);
  EXPECT_EQ(receive.findOutput("address")->value().toString(), "/fader/3");
  EXPECT_FLOAT_EQ(
      static_cast<float>(receive.findOutput("value")->value().toReal()), 0.3f);
  receive.stopNode();
  send.stopNode();
  server.finalize();
}

TEST(PhOscNodes, AReceiveLearnsTheAddressOfTheNextMessage) {
  PhNetworkServer server;
  ASSERT_TRUE(server.initialize());
  const uint16_t port = freeUdpPort();

  PhOscReceiveNode receive;
  receive.setNetworkServer(&server);
  receive.setPort(port);
  receive.setAddress("/old");
  receive.startNode();
  const auto runUntil = [&](const auto &done) {
    for (int i = 0; i < 200 && !done(); ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
      receive.process();
    }
    return done();
  };
  const auto address = [&] {
    return receive.findOutput("address")->value().toString();
  };

  // One that has come but is not read yet is not the next one.
  sendTo(port, phOscEncode({"/old", {PhVariant(int32_t{1})}}));
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
  receive.setLearn(true);
  receive.process();
  EXPECT_TRUE(receive.learn());

  // The first of a bundle; the rest of it was for others.
  const std::vector<PhOscMessage> bundle = {{"/fader/3", {PhVariant(0.5f)}},
                                            {"/fader/4", {PhVariant(0.9f)}}};
  sendTo(port, phOscEncodeBundle(bundle));
  ASSERT_TRUE(runUntil([&] { return !receive.learn(); }));
  EXPECT_EQ(receive.address(), "/fader/3");
  EXPECT_EQ(address(), "/fader/3");
  EXPECT_EQ(receive.findOutput("count")->value().toInteger(), 1)
      << "the message it learns from counts";
  EXPECT_FLOAT_EQ(
      static_cast<float>(receive.findOutput("value")->value().toReal()), 0.5f);

  // And from then on it is the only one.
  sendTo(port, phOscEncode({"/fader/4", {PhVariant(0.1f)}}));
  sendTo(port, phOscEncode({"/fader/3", {PhVariant(0.7f)}}));
  ASSERT_TRUE(runUntil(
      [&] { return receive.findOutput("value")->value().toReal() > 0.6; }));
  EXPECT_EQ(address(), "/fader/3");
  EXPECT_EQ(receive.address(), "/fader/3");
  receive.stopNode();
  server.finalize();
}
