#include "core/PhFrameStamp.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "PhZmq.hpp"
#include "PhZmqNodes.hpp"

#include <chrono>
#include <functional>
#include <string>
#include <thread>

#include <gtest/gtest.h>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace {

// Steps `step` until `done`, a few milliseconds apart, for at most two seconds.
bool stepUntil(const std::function<void()> &step,
               const std::function<bool()> &done) {
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  while (std::chrono::steady_clock::now() < until) {
    step();
    if (done())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return false;
}

void pulse(PhGraphNode &node, const char *input) {
  PhGraphPort *port = node.findInput(input);
  port->setValue(PhVariant(static_cast<double>(port->revision() + 1)));
}

std::string inproc(const char *what) {
  return std::string("inproc://phtest-") + what;
}

// A TCP port no other run of this test takes at the same time.
int freePort() {
#ifdef _WIN32
  const int pid = _getpid();
#else
  const int pid = static_cast<int>(getpid());
#endif
  return 20000 + pid % 20000;
}

} // namespace

TEST(PhZmqSocket, AMessageOfSeveralFramesArrivesWhole) {
  PhZmqSocket pull, push;
  std::string error;
  ASSERT_TRUE(pull.open(PhZmqPattern::Pull, inproc("frames"), true, error))
      << error;
  ASSERT_TRUE(push.open(PhZmqPattern::Push, inproc("frames"), false, error))
      << error;
  ASSERT_TRUE(push.send({"one", std::string("t\0o", 3), ""}, error)) << error;
  std::vector<std::string> frames;
  ASSERT_TRUE(stepUntil([] {}, [&] { return pull.receive(frames, error); }));
  ASSERT_EQ(frames.size(), 3u);
  EXPECT_EQ(frames[0], "one");
  EXPECT_EQ(frames[1], std::string("t\0o", 3));
  EXPECT_EQ(frames[2], "");
  // Nothing more: false, with nothing wrong.
  EXPECT_FALSE(pull.receive(frames, error));
  EXPECT_TRUE(error.empty());
}

TEST(PhZmqSocket, SaysWhyItCannotOpen) {
  PhZmqSocket socket;
  std::string error;
  EXPECT_FALSE(socket.open(PhZmqPattern::Publish, "nowhere", true, error));
  EXPECT_NE(error.find("nowhere"), std::string::npos);
  EXPECT_FALSE(socket.isOpen());
  // Two cannot bind one place.
  PhZmqSocket first, second;
  ASSERT_TRUE(first.open(PhZmqPattern::Pull, inproc("twice"), true, error));
  EXPECT_FALSE(second.open(PhZmqPattern::Pull, inproc("twice"), true, error));
}

TEST(PhZmqNodes, ASubscriberHearsItsTopicsOverTcp) {
  const std::string port = std::to_string(freePort());
  PhZmqSendNode publisher;
  publisher.setEndpoint("tcp://127.0.0.1:" + port);
  publisher.onStart();
  PhZmqReceiveNode subscriber;
  subscriber.setEndpoint("tcp://127.0.0.1:" + port);
  subscriber.setSubscribe("people");
  subscriber.onStart();
  ASSERT_EQ(publisher.findOutput("error")->value().toString(), "");
  ASSERT_EQ(subscriber.findOutput("error")->value().toString(), "");

  // A subscriber hears only what is published after it has joined, so publish
  // until it does.
  int sent = 0;
  const bool heard = stepUntil(
      [&] {
        publisher.findInput("topic")->setValue(
            PhVariant(std::string(sent % 2 ? "weather" : "people")));
        publisher.findInput("data")->setValue(
            PhVariant(std::string("a\0b", 3) + std::to_string(sent++)));
        publisher.process();
        subscriber.process();
      },
      [&] { return subscriber.findOutput("data")->value().isValid(); });
  ASSERT_TRUE(heard);
  EXPECT_EQ(subscriber.findOutput("topic")->value().toString(), "people");
  EXPECT_EQ(subscriber.findOutput("parts")->value().toDouble(), 2.0);
  const std::string data = subscriber.findOutput("data")->value().toString();
  EXPECT_EQ(data.substr(0, 3), std::string("a\0b", 3));
  // Only the even ones went to "people".
  EXPECT_EQ(std::stoi(data.substr(3)) % 2, 0);
  publisher.onStop();
  subscriber.onStop();
}

TEST(PhZmqNodes, AQueueGivesEveryMessageInOrder) {
  PhZmqReceiveNode puller;
  puller.setPattern(PhZmqReceivePattern::Pull);
  puller.setEndpoint(inproc("queue"));
  puller.setBind(true);
  puller.setQueue(true);
  puller.onStart();
  PhZmqSendNode pusher;
  pusher.setPattern(PhZmqSendPattern::Push);
  pusher.setEndpoint(inproc("queue"));
  pusher.setBind(false);
  pusher.onStart();
  for (int i = 0; i < 5; ++i) {
    pusher.findInput("data")->setValue(PhVariant(std::to_string(i)));
    pusher.process();
    EXPECT_TRUE(pusher.findOutput("success")->value().toBool());
  }
  std::vector<std::string> got;
  stepUntil(
      [&] {
        const uint64_t before = puller.findOutput("received")->revision();
        puller.process();
        if (puller.findOutput("received")->revision() != before)
          got.push_back(puller.findOutput("data")->value().toString());
      },
      [&] { return got.size() >= 5; });
  EXPECT_EQ(got, (std::vector<std::string>{"0", "1", "2", "3", "4"}));
}

TEST(PhZmqNodes, TheLatestWhenNotQueued) {
  PhZmqReceiveNode puller;
  puller.setPattern(PhZmqReceivePattern::Pull);
  puller.setEndpoint(inproc("latest"));
  puller.setBind(true);
  puller.onStart();
  PhZmqSocket push;
  std::string error;
  ASSERT_TRUE(push.open(PhZmqPattern::Push, inproc("latest"), false, error));
  for (int i = 0; i < 5; ++i)
    ASSERT_TRUE(push.send({std::to_string(i)}, error));
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  puller.process();
  EXPECT_EQ(puller.findOutput("data")->value().toString(), "4");
  EXPECT_EQ(puller.findOutput("count")->value().toDouble(), 5.0);
}

TEST(PhZmqNodes, ARequestGetsItsReply) {
  PhZmqReplyNode replier;
  replier.setEndpoint(inproc("ask"));
  replier.findInput("reply")->setValue(PhVariant(std::string("ok")));
  replier.onStart();
  PhZmqRequestNode asker;
  asker.setEndpoint(inproc("ask"));
  asker.onStart();
  asker.findInput("data")->setValue(PhVariant(std::string("hello")));
  pulse(asker, "send");
  ASSERT_TRUE(stepUntil(
      [&] {
        asker.process();
        replier.process();
      },
      [&] { return asker.findOutput("reply")->value().toString() == "ok"; }));
  EXPECT_EQ(replier.findOutput("request")->value().toString(), "hello");
  EXPECT_FALSE(asker.findOutput("busy")->value().toBool());
}

TEST(PhZmqNodes, NoReplyInTimeFailsAndTheNextStillGoes) {
  PhZmqRequestNode asker;
  asker.setEndpoint(inproc("silent"));
  asker.setTimeout(0.1f);
  asker.onStart();
  // Bound, so the request goes, but never answering yet: the reply node is
  // not stepped.
  PhZmqReplyNode replier;
  replier.setEndpoint(inproc("silent"));
  replier.findInput("reply")->setValue(PhVariant(std::string("late")));
  replier.onStart();
  const uint64_t failed = asker.findOutput("failed")->revision();
  pulse(asker, "send");
  ASSERT_TRUE(stepUntil(
      [&] { asker.process(); },
      [&] { return asker.findOutput("failed")->revision() != failed; }));
  EXPECT_EQ(asker.findOutput("error")->value().toString(), "No reply in time");

  // Now it answers: the first request's reply comes late and is not taken
  // for the second's.
  pulse(asker, "send");
  ASSERT_TRUE(stepUntil(
      [&] {
        asker.process();
        replier.process();
      },
      [&] { return asker.findOutput("reply")->value().toString() == "late"; }));
}

TEST(PhZmqNodes, AReplyWithNothingToWaitForAnswersAtOnce) {
  // Nothing wired into respond: what is on `reply` goes back straight away.
  PhZmqReplyNode replier;
  replier.setEndpoint(inproc("slow"));
  replier.setTimeout(0.05f);
  replier.findInput("reply")->setValue(PhVariant(std::string("default")));
  replier.onStart();
  PhZmqSocket ask;
  std::string error;
  ASSERT_TRUE(ask.open(PhZmqPattern::Request, inproc("slow"), false, error));
  ASSERT_TRUE(ask.send({"q"}, error));
  std::vector<std::string> frames;
  ASSERT_TRUE(stepUntil([&] { replier.process(); },
                        [&] { return ask.receive(frames, error); }));
  ASSERT_EQ(frames.size(), 1u);
  EXPECT_EQ(frames[0], "default");
}

TEST(PhZmqSocket, CloseAllEndsEverySocketAndTheyOpenAgain) {
  PhZmqReceiveNode puller;
  puller.setPattern(PhZmqReceivePattern::Pull);
  puller.setEndpoint(inproc("again"));
  puller.setBind(true);
  puller.onStart();
  PhZmqSocket::closeAll();
  // Started again, a node opens again, in a new context.
  puller.onStart();
  PhZmqSocket push;
  std::string error;
  ASSERT_TRUE(push.open(PhZmqPattern::Push, inproc("again"), false, error))
      << error;
  ASSERT_TRUE(push.send({"back"}, error));
  ASSERT_TRUE(stepUntil(
      [&] { puller.process(); },
      [&] { return puller.findOutput("data")->value().toString() == "back"; }));
  PhZmqSocket::closeAll();
}
