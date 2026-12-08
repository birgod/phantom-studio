#include "os/PhSharedMemory.hpp"

#include "core/PhFrameStamp.hpp"
#include "scene/graph/PhGraphPort.hpp"
#include "scene/graph/nodes/os/PhSharedMemoryNodes.hpp"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

#include <gtest/gtest.h>

namespace {

// A name no other run uses at the same time.
std::string uniqueName(const char *what) {
  return std::string("phtest-") + what + "-" +
         std::to_string(PhFrameStamp::now() % 1'000'000'007);
}

} // namespace

TEST(PhSharedMemory, AnotherOpeningSeesWhatIsWritten) {
  const std::string name = uniqueName("open");
  std::string error;
  auto writer = PhSharedMemory::create(name, 4096, &error);
  ASSERT_TRUE(writer) << error;
  EXPECT_TRUE(writer->madeHere());
  EXPECT_GE(writer->size(), 4096u);

  auto reader = PhSharedMemory::open(name, &error);
  ASSERT_TRUE(reader) << error;
  EXPECT_FALSE(reader->madeHere());
  EXPECT_FALSE(reader->readMessage()); // nothing written yet

  ASSERT_TRUE(writer->writeMessage("hello", 42));
  const auto first = reader->readMessage();
  ASSERT_TRUE(first);
  EXPECT_EQ(first->bytes, "hello");
  EXPECT_EQ(first->timeNs, 42);
  EXPECT_EQ(first->sequence % 2, 0u);
  // The same one again is not new.
  EXPECT_FALSE(reader->readMessage(first->sequence));
  ASSERT_TRUE(writer->writeMessage(std::string("a\0b", 3), 43));
  const auto second = reader->readMessage(first->sequence);
  ASSERT_TRUE(second);
  EXPECT_EQ(second->bytes, std::string("a\0b", 3));
  EXPECT_EQ(second->sequence, first->sequence + 2);

  // What does not fit is not written.
  EXPECT_FALSE(writer->writeMessage(std::string(4096, 'x'), 0));
}

TEST(PhSharedMemory, NamesAndSizesItRefuses) {
  std::string error;
  EXPECT_FALSE(PhSharedMemory::create("a/b", 64, &error));
  EXPECT_FALSE(PhSharedMemory::create("", 64, &error));
  EXPECT_FALSE(PhSharedMemory::create(uniqueName("zero"), 0, &error));
  EXPECT_FALSE(PhSharedMemory::open(uniqueName("nobody"), &error));
  EXPECT_NE(error.find("no block"), std::string::npos);

  // One there already and too small is not grown under whoever has it.
  const std::string name = uniqueName("small");
  auto small = PhSharedMemory::create(name, 128, &error);
  ASSERT_TRUE(small) << error;
  EXPECT_FALSE(PhSharedMemory::create(name, 1 << 20, &error));
  EXPECT_NE(error.find("smaller"), std::string::npos);
  // Large enough: the same block.
  auto again = PhSharedMemory::create(name, 64, &error);
  ASSERT_TRUE(again) << error;
  EXPECT_FALSE(again->madeHere());
}

#ifndef _WIN32
TEST(PhSharedMemory, TheNameGoesWithWhoMadeIt) {
  const std::string name = uniqueName("gone");
  {
    auto made = PhSharedMemory::create(name, 64);
    ASSERT_TRUE(made);
    EXPECT_TRUE(PhSharedMemory::open(name));
  }
  EXPECT_FALSE(PhSharedMemory::open(name));
}
#endif

TEST(PhSharedMemory, AReaderNeverGetsHalfAMessage) {
  // Every message is one byte over and over; a torn one has two. The writer
  // never pauses, so most reads overlap a write and are given up -- which is
  // the contract (nothing rather than half). What is counted is how many came
  // whole, not how fast: a reader on a slow core gets a handful a second.
  const std::string name = uniqueName("torn");
  auto writer = PhSharedMemory::create(name, 1 << 16);
  auto reader = PhSharedMemory::open(name);
  ASSERT_TRUE(writer && reader);
  std::atomic<bool> stop{false};
  std::thread writing([&] {
    for (int i = 0; !stop; ++i)
      writer->writeMessage(std::string(32000, static_cast<char>('a' + i % 26)),
                           i);
  });
  constexpr int kEnough = 20;
  int read = 0, torn = 0;
  uint64_t last = 0;
  const int64_t until = PhFrameStamp::now() + 10'000'000'000;
  while (read < kEnough && PhFrameStamp::now() < until) {
    if (const auto message = reader->readMessage(last)) {
      last = message->sequence;
      ++read;
      if (message->bytes.find_first_not_of(message->bytes.front()) !=
          std::string::npos)
        ++torn;
    }
  }
  stop = true;
  writing.join();
  ASSERT_GT(read, 0) << "nothing was read whole to look at";
  EXPECT_EQ(torn, 0);
}

TEST(PhSharedMemoryNodes, WhatOneWritesTheOtherReads) {
  const std::string name = uniqueName("nodes");
  PhSharedMemoryReadNode reader;
  reader.setMemoryName(name);
  reader.onStart();
  reader.process(); // nothing there yet
  EXPECT_FALSE(reader.findOutput("open")->value().toBool());

  PhSharedMemoryWriteNode writer;
  writer.setMemoryName(name);
  writer.setSize(1024);
  writer.onStart();
  writer.findInput("data")->setValue(PhVariant(std::string("one\0two", 7)));
  writer.process();
  ASSERT_TRUE(writer.findOutput("success")->value().toBool())
      << writer.findOutput("error")->value().toString();

  // The reader looks again a second later.
  const int64_t until = PhFrameStamp::now() + 2'000'000'000;
  while (!reader.findOutput("open")->value().toBool() &&
         PhFrameStamp::now() < until) {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    reader.process();
  }
  ASSERT_TRUE(reader.findOutput("open")->value().toBool());
  EXPECT_EQ(reader.findOutput("data")->value().toString(),
            std::string("one\0two", 7));
  const uint64_t pulses = reader.findOutput("received")->revision();
  reader.process(); // nothing new
  EXPECT_EQ(reader.findOutput("received")->revision(), pulses);

  // Too big for the block.
  writer.findInput("data")->setValue(PhVariant(std::string(2000, 'x')));
  writer.process();
  EXPECT_FALSE(writer.findOutput("success")->value().toBool());
  EXPECT_NE(writer.findOutput("error")->value().toString().find("fit"),
            std::string::npos);
  writer.onStop();
  reader.onStop();
}

#ifndef _WIN32
TEST(PhSharedMemory, PythonReadsItAndWritesIt) {
  // Python's multiprocessing.shared_memory opens the same block by the same
  // name, and reads the header with struct.
  if (std::system("python3 -c 'import multiprocessing.shared_memory' "
                  ">/dev/null 2>&1") != 0)
    GTEST_SKIP() << "No python3";
  const std::string name = uniqueName("python");
  auto writer = PhSharedMemory::create(name, 4096);
  ASSERT_TRUE(writer);
  ASSERT_TRUE(writer->writeMessage("from phantom", 7));

  const auto script =
      std::filesystem::temp_directory_path() / ("phshm-" + name + ".py");
  {
    std::ofstream out(script);
    out << "import struct, sys\n"
           "from multiprocessing import shared_memory\n"
           // track= is Python 3.13; before it, attaching also registers
           // the segment to be unlinked when this process exits.
           "try:\n"
           "    shm = shared_memory.SharedMemory(name=sys.argv[1], "
           "track=False)\n"
           "except TypeError:\n"
           "    from multiprocessing import resource_tracker\n"
           "    shm = shared_memory.SharedMemory(name=sys.argv[1])\n"
           "    resource_tracker.unregister(shm._name, 'shared_memory')\n"
           "magic, version, seq, length, t = struct.unpack_from('<4sIQQq', "
           "shm.buf, 0)\n"
           "print(magic.decode(), version, seq % 2, length, t, "
           "bytes(shm.buf[32:32 + length]).decode())\n"
           "reply = b'from python'\n"
           "struct.pack_into('<Q', shm.buf, 8, seq + 1)\n"
           "struct.pack_into('<Qq', shm.buf, 16, len(reply), 9)\n"
           "shm.buf[32:32 + len(reply)] = reply\n"
           "struct.pack_into('<Q', shm.buf, 8, seq + 2)\n"
           "shm.close()\n";
  }
  const std::string command = "python3 -I " + script.string() + " " + name;
  FILE *pipe = popen(command.c_str(), "r");
  ASSERT_TRUE(pipe);
  char line[256] = {};
  const bool got = std::fgets(line, sizeof line, pipe) != nullptr;
  const int status = pclose(pipe);
  std::filesystem::remove(script);
  ASSERT_TRUE(got);
  EXPECT_EQ(status, 0);
  EXPECT_EQ(std::string(line), "PHSM 1 0 12 7 from phantom\n");

  const auto reply = writer->readMessage();
  ASSERT_TRUE(reply);
  EXPECT_EQ(reply->bytes, "from python");
  EXPECT_EQ(reply->timeNs, 9);
}
#endif
