#include "scene/PhSceneFlowJournal.hpp"

#include "PhEngine.hpp"
#include "core/PhDateTime.hpp"
#include "core/PhLog.hpp"
#include "os/PhAtomicFile.hpp"
#include "os/PhFilePath.hpp"
#include "PhProject.hpp"

#include <condition_variable>
#include <deque>
#include <format>
#include <fstream>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>

#include <nlohmann/json.hpp>

namespace {

namespace fs = std::filesystem;
using json = nlohmann::json;

// A name as a file can have it.
std::string fileName(std::string name) {
  for (char &each : name)
    if (static_cast<unsigned char>(each) < 0x20 ||
        std::string_view("<>:\"/\\|?*").find(each) != std::string_view::npos)
      each = '-';
  while (!name.empty() && (name.back() == '.' || name.back() == ' '))
    name.pop_back();
  return name.empty() ? std::string("Untitled") : name;
}

// A cell of the table. One that a spreadsheet would take for a formula is a
// text all the same: names come from whoever made the show.
std::string cell(std::string text) {
  if (text.find_first_of("=+-@") == 0)
    text.insert(text.begin(), '\'');
  if (text.find_first_of(",\"\r\n") == std::string::npos)
    return text;
  std::string quoted = "\"";
  for (const char each : text)
    quoted += each == '"' ? std::string("\"\"") : std::string(1, each);
  return quoted + '"';
}

void append(const fs::path &file, const std::string &row) {
  std::error_code ignored;
  fs::create_directories(file.parent_path(), ignored);
  const bool isNew = !fs::exists(file, ignored);
  std::ofstream out(file, std::ios::binary | std::ios::app);
  // ⚠️ With the mark at its front: a spreadsheet takes the names for the
  // machine's own code page without.
  if (isNew)
    out << "\xEF\xBB\xBF"
           "time,event,state,before,seconds before,message\r\n";
  out << row << "\r\n";
  out.flush();
  if (!out)
    PH_LOG_WARN("Scene Flow: cannot write to {}", PhFilePath::toUtf8(file));
}

fs::path fileOf(const std::string &asset) {
  return PhSceneFlowJournal::folder() / (fileName(asset) + ".json");
}

} // namespace

struct PhSceneFlowJournal::Impl {
  std::mutex mutex;
  std::condition_variable changed;
  std::deque<std::function<void()>> work;
  bool isWorking = false;
  bool isOver = false;
  std::thread thread; // once there is something to write

  void add(std::function<void()> job) {
    {
      std::lock_guard lock(mutex);
      work.push_back(std::move(job));
      if (!thread.joinable())
        thread = std::thread([this] { run(); });
    }
    changed.notify_all();
  }
  void run() {
    std::unique_lock lock(mutex);
    while (true) {
      changed.wait(lock, [this] { return isOver || !work.empty(); });
      if (work.empty())
        return;
      const auto job = std::move(work.front());
      work.pop_front();
      isWorking = true;
      lock.unlock();
      job();
      lock.lock();
      isWorking = false;
      changed.notify_all();
    }
  }
};

PhSceneFlowJournal::PhSceneFlowJournal() : _impl(std::make_unique<Impl>()) {}

PhSceneFlowJournal::~PhSceneFlowJournal() {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->isOver = true;
  }
  _impl->changed.notify_all();
  if (_impl->thread.joinable())
    _impl->thread.join();
}

fs::path PhSceneFlowJournal::folder() {
  const PhProject *project = PhEngine::instance().project();
  return PhFilePath::resolve("local://scene-flows") /
         PhFilePath::fromUtf8(fileName(project ? project->name() : ""));
}

void PhSceneFlowJournal::write(const std::string &flow, Line line) {
  const PhDateTime now = PhDateTime::now();
  const fs::path file =
      folder() /
      PhFilePath::fromUtf8(std::format("{} {:04}-{:02}.csv", fileName(flow),
                                       now.year(), now.month()));
  std::string time = now.toIso8601();
  if (const size_t day = time.find('T'); day != std::string::npos)
    time[day] = ' ';
  std::string row = std::format(
      "{},{},{},{},{},{}", time, cell(line.event), cell(line.state),
      cell(line.before),
      line.before.empty() ? std::string() : std::format("{:.1f}", line.seconds),
      cell(line.message));
  _impl->add([file, row = std::move(row)] { append(file, row); });
}

void PhSceneFlowJournal::keep(const std::string &asset, Kept kept) {
  _impl->add([file = fileOf(asset), kept = std::move(kept)] {
    std::error_code ignored;
    fs::create_directories(file.parent_path(), ignored);
    const json text = {{"state", kept.stateId},
                       {"resumed", kept.resumed},
                       {"ended", kept.isEnded}};
    if (!phWriteFileAtomically(PhFilePath::toUtf8(file), text.dump(2)))
      PH_LOG_WARN("Scene Flow: cannot write to {}", PhFilePath::toUtf8(file));
  });
}

std::optional<PhSceneFlowJournal::Kept>
PhSceneFlowJournal::kept(const std::string &asset) {
  flush();
  std::ifstream in(fileOf(asset), std::ios::binary);
  const json text = json::parse(in, nullptr, false);
  if (!text.is_object())
    return std::nullopt;
  Kept kept;
  if (const auto it = text.find("state"); it != text.end() && it->is_string())
    kept.stateId = it->get<std::string>();
  if (const auto it = text.find("resumed");
      it != text.end() && it->is_number_integer())
    kept.resumed = it->get<int>();
  if (const auto it = text.find("ended"); it != text.end() && it->is_boolean())
    kept.isEnded = it->get<bool>();
  return kept.stateId.empty() ? std::nullopt : std::optional(std::move(kept));
}

void PhSceneFlowJournal::flush() {
  std::unique_lock lock(_impl->mutex);
  _impl->changed.wait(
      lock, [this] { return _impl->work.empty() && !_impl->isWorking; });
}
