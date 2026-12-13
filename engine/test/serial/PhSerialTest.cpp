#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/nodes/serial/PhSerialReadNode.hpp"
#include "scene/graph/nodes/serial/PhSerialWriteNode.hpp"
#include "serial/PhSerialPort.hpp"
#include "serial/PhSerialServer.hpp"

#include <chrono>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

// Reflection is platform-independent; the I/O tests below are POSIX-only (they
// use a pseudo-terminal as a loopback stand-in for a real serial device).
TEST(PhSerialReadNode, PathPropertyUsesSerialWidget) {
  PhTypeInfo *type = PhTypeRegistry::getTypeByName("SerialReadNode");
  ASSERT_NE(type, nullptr);
  PhPropertyInfo *prop = type->getProperty("path");
  ASSERT_NE(prop, nullptr);
  EXPECT_EQ(prop->getMetadata("widget").toString(), "serialPort");
}

TEST(PhSerialReadNode, ParityIsEnum) {
  PhTypeInfo *type = PhTypeRegistry::getTypeByName("SerialReadNode");
  ASSERT_NE(type, nullptr);
  PhPropertyInfo *prop = type->getProperty("parity");
  ASSERT_NE(prop, nullptr);
  // The property stores an int tagged with its enum via metadata (as the editor
  // resolves the dropdown), matching the convention used by other enum nodes.
  EXPECT_EQ(prop->getMetadata("enum").toString(), "SerialParity");
}

#if !defined(_WIN32)

#include <cstdlib>

#include <fcntl.h>
#include <poll.h>
#include <unistd.h>

namespace {

// A pseudo-terminal pair: the "master" is the test's end, `slavePath` is what
// PhSerialPort/PhSerialServer opens as if it were a serial device.
struct Pty {
  int master = -1;
  std::string slavePath;

  bool open() {
    master = posix_openpt(O_RDWR | O_NOCTTY);
    if (master < 0)
      return false;
    if (grantpt(master) != 0 || unlockpt(master) != 0)
      return false;
    const char *name = ptsname(master);
    if (!name)
      return false;
    slavePath = name;
    return true;
  }
  void writeMaster(const std::string &s) {
    ssize_t r = ::write(master, s.data(), s.size());
    (void)r;
  }
  bool readMaster(std::string &out, int timeoutMs) {
    pollfd pfd{master, POLLIN, 0};
    if (::poll(&pfd, 1, timeoutMs) <= 0)
      return false;
    char buf[256];
    ssize_t n = ::read(master, buf, sizeof(buf));
    if (n <= 0)
      return false;
    out.assign(buf, static_cast<size_t>(n));
    return true;
  }
  ~Pty() {
    if (master >= 0)
      ::close(master);
  }
};

} // namespace

TEST(PhSerialPort, Loopback) {
  Pty pty;
  ASSERT_TRUE(pty.open());

  PhSerialPort port;
  ASSERT_TRUE(port.open(pty.slavePath, PhSerialConfig{}));

  pty.writeMaster("hello");
  std::string in;
  ASSERT_EQ(port.readFor(in, std::chrono::milliseconds(500)), 5);
  EXPECT_EQ(in, "hello");

  EXPECT_EQ(port.write("world"), 5);
  std::string out;
  ASSERT_TRUE(pty.readMaster(out, 500));
  EXPECT_EQ(out, "world");
}

TEST(PhSerialServer, MultiSubscriberAndConfigConflict) {
  Pty pty;
  ASSERT_TRUE(pty.open());

  PhSerialServer server;
  ASSERT_TRUE(server.initialize());

  std::mutex mutex;
  std::string dataA, dataB;
  const auto subA = server.subscribe(pty.slavePath, PhSerialConfig{},
                                     [&](const std::string &d) {
                                       std::lock_guard<std::mutex> lock(mutex);
                                       dataA += d;
                                     });
  const auto subB = server.subscribe(pty.slavePath, PhSerialConfig{},
                                     [&](const std::string &d) {
                                       std::lock_guard<std::mutex> lock(mutex);
                                       dataB += d;
                                     });
  ASSERT_NE(subA, 0u);
  ASSERT_NE(subB, 0u);

  // A conflicting line setting on the already-open port is rejected.
  PhSerialConfig other;
  other.baud = 9600;
  EXPECT_EQ(server.subscribe(pty.slavePath, other, [](const std::string &) {}),
            0u);

  pty.writeMaster("ping");
  for (int i = 0; i < 100; ++i) {
    {
      std::lock_guard<std::mutex> lock(mutex);
      if (dataA == "ping" && dataB == "ping")
        break;
    } // release before sleeping so the reader-thread callback can take it
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  {
    std::lock_guard<std::mutex> lock(mutex);
    EXPECT_EQ(dataA, "ping");
    EXPECT_EQ(dataB, "ping");
  }

  // send() writes to the shared handle; it reaches the master end.
  ASSERT_TRUE(server.send(pty.slavePath, "pong"));
  std::string out;
  ASSERT_TRUE(pty.readMaster(out, 500));
  EXPECT_EQ(out, "pong");

  server.unsubscribe(subA);
  server.unsubscribe(subB);
  server.finalize();
}

TEST(PhSerialReadNode, OutputsLatestLine) {
  Pty pty;
  ASSERT_TRUE(pty.open());

  PhSerialServer server;
  ASSERT_TRUE(server.initialize());

  PhSerialReadNode node;
  node.setSerialServer(&server);
  node.setPath(pty.slavePath);
  node.sceneStart();

  auto waitForLine = [&](const std::string &expected) {
    for (int i = 0; i < 100; ++i) {
      node.process();
      auto outputs = node.getOutputs();
      if (outputs.size() >= 2 && outputs[1]->value().toString() == expected)
        return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
  };

  pty.writeMaster("abc\r\n"); // CR before LF must be stripped
  EXPECT_TRUE(waitForLine("abc"));
  pty.writeMaster("def\n");
  EXPECT_TRUE(waitForLine("def"));

  node.sceneStop();
  server.finalize();
}

namespace {
// Bytes written to the pty arrive at the port's reader in their own time.
void letArrive() {
  std::this_thread::sleep_for(std::chrono::milliseconds(100));
}
} // namespace

// Two chunks between two steps were one lost chunk: "data" held the latest.
TEST(PhSerialReadNode, EveryByteBetweenStepsComesOut) {
  Pty pty;
  ASSERT_TRUE(pty.open());
  PhSerialServer server;
  ASSERT_TRUE(server.initialize());
  PhSerialReadNode node;
  node.setSerialServer(&server);
  node.setPath(pty.slavePath);
  node.sceneStart();
  auto *data = node.findOutput("data");
  auto *received = node.findOutput("received");

  pty.writeMaster("ab");
  letArrive();
  pty.writeMaster("cd");
  letArrive();
  const uint64_t before = received->revision();
  node.process();
  EXPECT_EQ(data->value().toString(), "abcd");
  EXPECT_EQ(received->revision(), before + 1);

  // Nothing new: no pulse, and the bytes are not given out again.
  node.process();
  EXPECT_EQ(received->revision(), before + 1);

  // The same bytes again are news.
  pty.writeMaster("abcd");
  letArrive();
  node.process();
  EXPECT_EQ(data->value().toString(), "abcd");
  EXPECT_EQ(received->revision(), before + 2);

  node.sceneStop();
  server.finalize();
}

TEST(PhSerialReadNode, EveryLineComesOutInTurn) {
  Pty pty;
  ASSERT_TRUE(pty.open());
  PhSerialServer server;
  ASSERT_TRUE(server.initialize());
  PhSerialReadNode node;
  node.setSerialServer(&server);
  node.setPath(pty.slavePath);
  node.sceneStart();
  auto *line = node.findOutput("line");
  auto *received = node.findOutput("lineReceived");

  pty.writeMaster("one\r\ntwo\none\n");
  letArrive();
  std::vector<std::string> lines;
  uint64_t seen = received->revision();
  for (int i = 0; i < 4; ++i) {
    node.process();
    if (received->revision() != seen) {
      seen = received->revision();
      lines.push_back(line->value().toString());
    }
  }
  EXPECT_EQ(lines, (std::vector<std::string>{"one", "two", "one"}));

  // A line with no end in sight is left out, and the next one is whole.
  const std::string overlong = std::string(70 * 1024, 'x') + "\nnext\n";
  for (size_t at = 0; at < overlong.size(); at += 4096)
    pty.writeMaster(overlong.substr(at, 4096));
  letArrive();
  std::vector<std::string> after;
  for (int i = 0; i < 4; ++i) {
    node.process();
    if (received->revision() != seen) {
      seen = received->revision();
      after.push_back(line->value().toString());
    }
  }
  EXPECT_EQ(after, (std::vector<std::string>{"next"}));

  node.sceneStop();
  server.finalize();
}

TEST(PhSerialWriteNode, SendsOnTrigger) {
  Pty pty;
  ASSERT_TRUE(pty.open());

  PhSerialServer server;
  ASSERT_TRUE(server.initialize());

  PhSerialWriteNode node;
  EXPECT_EQ(node.executionPolicy(), PhGraphExecutionPolicy::OnExecute);
  node.setSerialServer(&server);
  node.setPath(pty.slavePath);
  node.sceneStart();

  node.getInputs()[1]->setValue(PhVariant(std::string("cmd")));
  node.getInputs()[0]->setValue(PhVariant(std::string("go")));
  node.process();

  std::string out;
  ASSERT_TRUE(pty.readMaster(out, 500));
  EXPECT_EQ(out, "cmd\n"); // appendNewline defaults on

  ASSERT_GT(node.getOutputs().size(), 1u);
  EXPECT_TRUE(node.getOutputs()[0]->value().toBool());
  EXPECT_EQ(node.getOutputs()[1]->value().toInteger(), 1);

  node.sceneStop();
  server.finalize();
}

#endif // !_WIN32
