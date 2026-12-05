#include "resource/database/PhSensorLoggerResource.hpp"

#include "core/PhFrameStamp.hpp"
#include "db/PhSqlBind.hpp"
#include "device/sensor/PhSensors.hpp"
#include "os/PhThread.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/PhResourceClaim.hpp"
#include "resource/database/PhDatabaseResource.hpp"
#include "resource/device/PhSensorSourceResource.hpp"

#include <chrono>
#include <deque>
#include <format>
#include <map>
#include <mutex>
#include <set>
#include <thread>

#include <nlohmann/json.hpp>

namespace {

using Clock = std::chrono::steady_clock;
using Outcome = PhDatabaseResource::Outcome;

constexpr auto kBetweenLooks = std::chrono::milliseconds(10);
constexpr auto kBetweenReports = std::chrono::milliseconds(500);
constexpr auto kBetweenTries = std::chrono::seconds(3);

const std::vector<std::string> kColumns = {"time_ns", "device", "sensor",
                                           "kind", "data"};

std::string jsonOf(const PhSensorFields &fields) {
  nlohmann::json object = nlohmann::json::object();
  for (const auto &field : fields)
    std::visit([&](const auto &value) { object[field.name] = value; },
               field.value);
  return object.dump();
}

int64_t unixNowNs() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(
             std::chrono::system_clock::now().time_since_epoch())
      .count();
}

// Sleeps `duration` unless stopped first.
bool waitFor(std::stop_token stop, Clock::duration duration) {
  const auto until = Clock::now() + duration;
  while (!stop.stop_requested() && Clock::now() < until)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  return !stop.stop_requested();
}

} // namespace

struct PhSensorLoggerResource::Impl {
  mutable std::mutex mutex;
  std::shared_ptr<PhSensorSourceResource> device;
  std::shared_ptr<PhDatabaseResource> database;
  std::string table = "sensor_log";
  std::vector<std::string> sensors;
  PhStatus status;

  // Touched only where the resource is edited.
  PhResourceClaim<PhSensorSourceResource> deviceClaim;
  PhResourceClaim<PhDatabaseResource> databaseClaim;
  std::jthread worker;

  void say(PhDiagnostic diagnostic) { status.report(std::move(diagnostic)); }

  bool makeTable(std::stop_token stop, PhDatabaseResource &db,
                 const std::string &table) {
    const auto driver = phFindSqlDriver(db.getDriver());
    const PhSqlDialect dialect = driver ? driver->dialect : PhSqlDialect();
    const std::string sql = std::format(
        "CREATE TABLE IF NOT EXISTS {} (time_ns BIGINT, device VARCHAR(255), "
        "sensor VARCHAR(255), kind VARCHAR(64), data TEXT)",
        phSqlQuoteTable(table, dialect));
    while (!stop.stop_requested()) {
      const Outcome made = db.run(sql, {}, PhSqlAccess::Write, stop);
      if (made.ok)
        return true;
      if (!stop.stop_requested())
        say(PhDiagnostic::error("Cannot make the table: " +
                                made.error.message));
      if (!waitFor(stop, kBetweenTries))
        break;
    }
    return false;
  }

  void run(std::stop_token stop, std::shared_ptr<PhSensorSourceResource> logged,
           std::shared_ptr<PhDatabaseResource> db, std::string table,
           std::vector<std::string> names) {
    PhThread::setCurrentThreadName("SensorLogger");
    if (!makeTable(stop, *db, table))
      return;

    const std::string deviceName = logged->getName();
    // Each sensor's samples taken so far. Holding the sensor keeps its address
    // from being another's.
    std::map<std::shared_ptr<PhSensor>, uint64_t> taken;
    std::deque<std::future<Outcome>> pending;
    std::set<std::string> left;
    uint64_t written = 0, failed = 0;
    std::string lastError;
    auto lastReport = Clock::now() - kBetweenReports;
    // Not waited for: rows held while the database is away would hold stop.
    const auto collect = [&] {
      while (!pending.empty() && pending.front().wait_for(std::chrono::seconds(
                                     0)) == std::future_status::ready) {
        const Outcome outcome = pending.front().get();
        pending.pop_front();
        if (outcome.ok) {
          ++written;
        } else {
          ++failed;
          lastError = outcome.error.message;
        }
      }
    };

    while (!stop.stop_requested()) {
      // Samples are stamped on the steady clock; the table wants the wall's.
      const int64_t toUnix = unixNowNs() - PhFrameStamp::now();
      std::map<std::shared_ptr<PhSensor>, uint64_t> seen;
      for (const auto &sensor : logged->getSensors()) {
        if (!names.empty() &&
            std::ranges::find(names, sensor->name()) == names.end())
          continue;
        if (!sensor->hasFields()) {
          left.insert(sensor->kind());
          continue;
        }
        // From when logging started, or from when it first appeared.
        const auto known = taken.find(sensor);
        uint64_t count =
            known != taken.end() ? known->second : sensor->frameCount();
        for (auto &row : sensor->fieldsSince(count))
          pending.push_back(
              db->insert(table, kColumns,
                         {row.timeNs + toUnix, deviceName, sensor->name(),
                          sensor->kind(), jsonOf(row.fields)}));
        seen[sensor] = count;
      }
      taken = std::move(seen);

      collect();
      if (Clock::now() - lastReport >= kBetweenReports) {
        lastReport = Clock::now();
        say(report(written, failed, lastError, left, taken.empty()));
      }
      std::this_thread::sleep_for(kBetweenLooks);
    }
    collect();
    say(report(written, failed, lastError, left, false, true));
  }

  static PhDiagnostic report(uint64_t written, uint64_t failed,
                             const std::string &lastError,
                             const std::set<std::string> &left, bool nothing,
                             bool done = false) {
    std::string text;
    if (nothing && written == 0)
      text = "Nothing the device has can be logged.";
    else
      text = std::format("{}{} rows.", done ? "Logged " : "Logging: ", written);
    if (!left.empty()) {
      std::string kinds;
      for (const std::string &kind : left)
        kinds += (kinds.empty() ? "" : ", ") + kind;
      text += std::format(" Not logged: {} (no fields).", kinds);
    }
    if (failed == 0)
      return PhDiagnostic::ok(text);
    return PhDiagnostic::warning(
        std::format("{} {} rows failed: {}", text, failed, lastError));
  }
};

PhSensorLoggerResource::PhSensorLoggerResource()
    : _impl(std::make_shared<Impl>()) {
  _impl->status.setOwner(this);
  _impl->status.info("Choose a device and a database, then log.");
}

PhSensorLoggerResource::~PhSensorLoggerResource() { stopLogging(); }

PhRef<PhSensorSourceResource> PhSensorLoggerResource::getDevice() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->device;
}
void PhSensorLoggerResource::setDevice(PhRef<PhSensorSourceResource> device) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->device == device.shared())
      return;
    _impl->device = device.shared();
  }
  stopLogging();
  notifyPropertyChanged("device");
}

PhRef<PhDatabaseResource> PhSensorLoggerResource::getDatabase() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->database;
}
void PhSensorLoggerResource::setDatabase(PhRef<PhDatabaseResource> database) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->database == database.shared())
      return;
    _impl->database = database.shared();
  }
  stopLogging();
  notifyPropertyChanged("database");
}

std::string PhSensorLoggerResource::getTable() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->table;
}
void PhSensorLoggerResource::setTable(const std::string &table) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->table == table)
      return;
    _impl->table = table;
  }
  stopLogging();
  notifyPropertyChanged("table");
}

std::vector<std::string> PhSensorLoggerResource::getSensors() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->sensors;
}
void PhSensorLoggerResource::setSensors(
    const std::vector<std::string> &sensors) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->sensors == sensors)
      return;
    _impl->sensors = sensors;
  }
  stopLogging();
  notifyPropertyChanged("sensors");
}

bool PhSensorLoggerResource::isLogging() const {
  return _impl->worker.joinable();
}
void PhSensorLoggerResource::setLogging(bool logging) {
  logging ? startLogging() : stopLogging();
}

void PhSensorLoggerResource::startLogging() {
  if (isLogging())
    return;
  std::shared_ptr<PhSensorSourceResource> device;
  std::shared_ptr<PhDatabaseResource> database;
  std::string table;
  std::vector<std::string> sensors;
  {
    std::lock_guard lock(_impl->mutex);
    device = _impl->device;
    database = _impl->database;
    table = _impl->table;
    sensors = _impl->sensors;
  }
  if (!device || !database) {
    _impl->say(PhDiagnostic::info(device ? "Choose the database to log to."
                                         : "Choose the device to log."));
    return;
  }
  if (table.empty()) {
    _impl->say(PhDiagnostic::info("Name the table to log to."));
    return;
  }
  _impl->deviceClaim = PhResourceClaim<PhSensorSourceResource>(device);
  _impl->deviceClaim.setActive(true);
  _impl->databaseClaim = PhResourceClaim<PhDatabaseResource>(database);
  _impl->databaseClaim.setActive(true);
  _impl->say(PhDiagnostic::ok("Logging: starting."));
  _impl->worker = std::jthread(
      [impl = _impl, device, database, table, sensors](std::stop_token stop) {
        impl->run(stop, device, database, table, sensors);
      });
  notifyPropertyChanged("logging");
}

void PhSensorLoggerResource::stopLogging() {
  if (!_impl->worker.joinable())
    return;
  _impl->worker.request_stop();
  _impl->worker.join();
  _impl->worker = {};
  _impl->deviceClaim.setActive(false);
  _impl->deviceClaim = {};
  // Released last: rows still waiting are written as the database stops
  // being used, when it is connected.
  _impl->databaseClaim.setActive(false);
  _impl->databaseClaim = {};
  notifyPropertyChanged("logging");
}

PhDiagnostic PhSensorLoggerResource::getStatus() const {
  return _impl->status.get();
}

PH_REGISTRATION {
  PhType<PhSensorLoggerResource>("SensorLoggerResource")
      .module("Resource")
      .constructor<>()
      .base_class<PhResource>()
      .type_meta(PhMeta::Category, "Database")
      .type_meta(PhMeta::AssetIcon, "database")
      .type_meta("label", std::string("Sensor Logger"))
      .type_meta(PhMeta::Description,
                 "Writes every sample of a device's sensors to a database "
                 "table as it comes: when, which sensor, and its values as "
                 "JSON.")
      .property("device", &PhSensorLoggerResource::getDevice,
                &PhSensorLoggerResource::setDevice)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "The device to log. It runs while logging, whether or not "
            "anything else uses it.")
      .property("database", &PhSensorLoggerResource::getDatabase,
                &PhSensorLoggerResource::setDatabase)
      .meta(PhMeta::NoClaim, true)
      .meta(PhMeta::Description,
            "The Database asset to write to; connected while logging.")
      .property("table", &PhSensorLoggerResource::getTable,
                &PhSensorLoggerResource::setTable)
      .meta(PhMeta::Description,
            "The table, made when it is not there: time_ns (Unix time), "
            "device, sensor, kind, data (JSON).")
      .property("sensors", &PhSensorLoggerResource::getSensors,
                &PhSensorLoggerResource::setSensors)
      .meta(PhMeta::Description,
            "The sensors to log, by name, one per line. Empty: every one "
            "whose samples have values (not pictures).")
      .property("logging", &PhSensorLoggerResource::isLogging,
                &PhSensorLoggerResource::setLogging)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Description, "On starts logging; off stops it.")
      .method("startLogging", &PhSensorLoggerResource::startLogging)
      .meta(PhMeta::AssetAction, "Log")
      .method("stopLogging", &PhSensorLoggerResource::stopLogging)
      .meta(PhMeta::AssetAction, "Stop Logging")
      .readonly_property("status", &PhSensorLoggerResource::getStatus)
      .meta(PhMeta::Transient, true);
}
