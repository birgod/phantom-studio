#include "PhMovieFileWriter.hpp"

#include <os/PhFilePath.hpp>
#include <os/PhThread.hpp>

#include <algorithm>
#include <system_error>

PhMovieFileWriter::PhMovieFileWriter(Limits limits) : _limits(limits) {}

PhMovieFileWriter::~PhMovieFileWriter() { close(); }

bool PhMovieFileWriter::open(const std::filesystem::path &path,
                             std::string &error) {
  close();
  _path = path;
  _queue.clear();
  _queued = 0;
  _written = 0;
  _closing = false;
  _error.clear();
  if (!_file.open(PhFilePath::toUtf8(path),
                  PhFile::WriteOnly | PhFile::Truncate)) {
    error = _file.errorString();
    return false;
  }
  _thread = std::thread([this] { run(); });
  return true;
}

void PhMovieFileWriter::fail(std::string why) {
  if (_error.empty())
    _error = std::move(why);
  _queue.clear();
  _queued = 0;
}

bool PhMovieFileWriter::write(std::vector<uint8_t> bytes) {
  return enqueue({std::move(bytes), std::nullopt});
}

bool PhMovieFileWriter::overwrite(uint64_t offset, std::vector<uint8_t> bytes) {
  return enqueue({std::move(bytes), offset});
}

bool PhMovieFileWriter::enqueue(Piece piece) {
  std::unique_lock lock(_mutex);
  if (!_thread.joinable())
    return false;
  if (_limits.waits)
    _room.wait(lock, [&] {
      return !_error.empty() || _queue.empty() ||
             _queued + piece.bytes.size() <= _limits.queuedBytes;
    });
  if (_closing || !_error.empty())
    return false;
  if (!_limits.waits && _queued + piece.bytes.size() > _limits.queuedBytes) {
    fail("the disk is too slow for this bitrate");
    return false;
  }
  _queued += piece.bytes.size();
  _queue.push_back(std::move(piece));
  _wake.notify_one();
  return true;
}

bool PhMovieFileWriter::close() {
  if (_thread.joinable()) {
    {
      std::lock_guard lock(_mutex);
      _closing = true;
      _wake.notify_one();
    }
    _thread.join();
    _file.close();
  }
  std::lock_guard lock(_mutex);
  return _error.empty();
}

uint64_t PhMovieFileWriter::written() const {
  std::lock_guard lock(_mutex);
  return _written;
}

std::string PhMovieFileWriter::error() const {
  std::lock_guard lock(_mutex);
  return _error;
}

void PhMovieFileWriter::run() {
  PhThread::setCurrentThreadName("PhMovieWrite");
  std::unique_lock lock(_mutex);
  for (;;) {
    _wake.wait(lock, [this] { return _closing || !_queue.empty(); });
    if (_queue.empty())
      return;
    const Piece piece = std::move(_queue.front());
    const std::vector<uint8_t> &bytes = piece.bytes;
    _queue.pop_front();
    lock.unlock();

    std::string why;
    std::error_code ec;
    const auto space = std::filesystem::space(_path.parent_path(), ec);
    // Stopped short of full, so that the file ends at a whole fragment and
    // the machine goes on working.
    if (!piece.offset && !ec &&
        space.available < _limits.reservedBytes + bytes.size())
      why = "the disk is full";
    else if ((piece.offset && !_file.seek(*piece.offset)) ||
             !_file.write(bytes) || !_file.flush() ||
             (piece.offset && !_file.seek(_file.size())))
      why = "the file cannot be written: " + _file.errorString();

    lock.lock();
    if (!why.empty()) {
      fail(std::move(why));
    } else {
      if (!piece.offset)
        _written += bytes.size();
      // fail() may have emptied the queue, and its count, meanwhile.
      _queued -= std::min(_queued, bytes.size());
    }
    _room.notify_all();
  }
}
