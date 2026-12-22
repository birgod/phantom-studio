#include "script/PhLspClient.hpp"

#include <serialization/PhArchive.hpp>

#include <QCoreApplication>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

#ifdef _WIN32
#include <cstdio>

#include <fcntl.h>
#include <io.h>
#endif

namespace fs = std::filesystem;

namespace {

std::string gProgram;

// A language server that answers every request with an empty object, the
// first after `delay`, and writes what it is told of the project's files to
// `log`, a line each: the type of the change and the file's name.
int serve(const std::string &log, std::chrono::milliseconds delay) {
#ifdef _WIN32
  _setmode(_fileno(stdin), _O_BINARY);
  _setmode(_fileno(stdout), _O_BINARY);
#endif
  std::ofstream told(log);
  while (std::cin) {
    size_t size = 0;
    for (std::string line; std::getline(std::cin, line) && line != "\r";)
      if (line.starts_with("Content-Length: "))
        size = std::stoul(line.substr(16));
    if (size == 0)
      return 0;
    std::string body(size, '\0');
    std::cin.read(body.data(), static_cast<std::streamsize>(size));
    const PhArchive message = PhArchive::fromJson(body);
    const std::string method = message.value("method", std::string());
    if (method == "exit")
      return 0;
    if (method == "workspace/didChangeWatchedFiles")
      for (const PhArchive &change : message["params"]["changes"].elements()) {
        const std::string uri = change.value("uri", std::string());
        told << change.value("type", 0) << " " << uri.substr(uri.rfind('/') + 1)
             << "\n"
             << std::flush;
      }
    if (message.find("id")) {
      std::this_thread::sleep_for(std::exchange(delay, {}));
      const std::string answer =
          std::format(R"({{"jsonrpc":"2.0","id":{},"result":{{}}}})",
                      message.value("id", 0));
      std::cout << "Content-Length: " << answer.size() << "\r\n\r\n"
                << answer << std::flush;
    }
  }
  return 0;
}

QString serverCommand(const fs::path &log, int delayMs = 0) {
  return QString::fromStdString(std::format(
      "\"{}\" --serve \"{}\" {}", gProgram, log.generic_string(), delayMs));
}

// Runs the events the client queues until it serves, or a while has passed.
bool waitUntilServing(const PhLspClient &client) {
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(10);
  while (!client.isRunning() && std::chrono::steady_clock::now() < deadline) {
    QCoreApplication::processEvents();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return client.isRunning();
}

fs::path scratchFolder() {
  const fs::path folder = fs::temp_directory_path() / "PhLspClientTest" /
                          std::to_string(std::random_device{}());
  fs::create_directories(folder);
  return folder;
}

} // namespace

// Catches the UI thread waiting for a server that takes its time to load the
// project.
TEST(PhLspClientTest, StartingDoesNotWaitForTheServerToAnswer) {
  const fs::path folder = scratchFolder();
  PhLspClient client;
  int readies = 0;
  QObject::connect(&client, &PhLspClient::ready, [&] { ++readies; });

  const auto before = std::chrono::steady_clock::now();
  ASSERT_TRUE(client.start(serverCommand(folder / "told.txt", 1500),
                           QString::fromStdString(folder.string()), "go"));
  EXPECT_LT(std::chrono::steady_clock::now() - before, std::chrono::seconds(1));
  EXPECT_FALSE(client.isRunning());
  EXPECT_TRUE(client.isServing(serverCommand(folder / "told.txt", 1500),
                               QString::fromStdString(folder.string())));

  EXPECT_TRUE(waitUntilServing(client));
  EXPECT_EQ(readies, 1);
  client.stop();
  std::error_code ec;
  fs::remove_all(folder, ec);
}

TEST(PhLspClientTest, AStartStoppedBeforeTheAnswerNeverServes) {
  const fs::path folder = scratchFolder();
  PhLspClient client;
  int readies = 0;
  QObject::connect(&client, &PhLspClient::ready, [&] { ++readies; });
  ASSERT_TRUE(client.start(serverCommand(folder / "told.txt", 300),
                           QString::fromStdString(folder.string()), "go"));
  client.stop();

  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(1);
  while (std::chrono::steady_clock::now() < until) {
    QCoreApplication::processEvents();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  EXPECT_EQ(readies, 0);
  EXPECT_FALSE(client.isRunning());
  std::error_code ec;
  fs::remove_all(folder, ec);
}

TEST(PhLspClientTest, TheServerHearsWhichOfTheProjectsFilesChanged) {
  const fs::path folder = scratchFolder();
  const fs::path log = folder / "told.txt";
  const std::string manifest = (folder / "go.mod").string();
  const std::string script = (folder / "spin.go").string();
  std::ofstream(manifest) << "module project\n";
  std::ofstream(script) << "package scripts\n";

  PhLspClient client;
  ASSERT_TRUE(client.start(serverCommand(log),
                           QString::fromStdString(folder.string()), "go"));
  ASSERT_TRUE(waitUntilServing(client));

  client.setProjectFiles({manifest, script});
  client.setProjectFiles({manifest, script}); // nothing new
  fs::last_write_time(script,
                      fs::last_write_time(script) + std::chrono::seconds(2));
  client.setProjectFiles({manifest, script});
  client.setProjectFiles({script});
  client.stop(); // the server has read it all once it answers

  std::ifstream told(log);
  std::vector<std::string> lines;
  for (std::string line; std::getline(told, line);)
    lines.push_back(line);
  EXPECT_EQ(lines, (std::vector<std::string>{"1 go.mod", "1 spin.go",
                                             "2 spin.go", "3 go.mod"}));
  told.close();
  std::error_code ec;
  fs::remove_all(folder, ec);
}

int main(int argc, char **argv) {
  if (argc == 4 && std::string(argv[1]) == "--serve")
    return serve(argv[2], std::chrono::milliseconds(std::stoi(argv[3])));
  gProgram = fs::absolute(argv[0]).generic_string();
  QCoreApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
