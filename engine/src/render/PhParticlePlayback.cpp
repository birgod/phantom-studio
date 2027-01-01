#include "render/PhParticlePlayback.hpp"

#include "gpu/PhGpuCommandBuffer.hpp"
#include "graph/PhShaderGraphCompiler.hpp"
#include "resource/color/PhColorLutResource.hpp"
#include "resource/graph/PhParticleGraphResource.hpp"
#include "resource/particle/PhParticleResource.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <algorithm>
#include <limits>
#include <utility>

PhParticlePlayback::PhParticlePlayback() = default;
PhParticlePlayback::~PhParticlePlayback() = default;

void PhParticlePlayback::advance(double seconds) {
  if (_state != PhPlaybackState::Playing)
    return;
  _position += std::max(0.0, seconds * _rate);
  if (_position >= end()) {
    _position = end();
    _state = PhPlaybackState::Ended;
  }
}

bool PhParticlePlayback::take(PhParticleResource *particles) {
  _hasAsset = particles != nullptr;
  if (!particles || _state == PhPlaybackState::Stopped) {
    _system.clear();
    return false;
  }
  auto settings = particles->settings();
  const bool regraphed = takeGraph(*particles);
  if (settings != _settings || regraphed) {
    if (settings != _settings) {
      _settings = std::move(settings);
      _system.setSettings(_settings);
    }
    // Playing, those alive go on and the new ones come as edited. Held still,
    // the moment shown is worked out again, or an edit would not be seen.
    if (_state != PhPlaybackState::Playing)
      _system.clear();
  }
  return true;
}

std::vector<PhParticleSystem::Follower>
PhParticlePlayback::lead(const std::vector<Follow> &followers) {
  std::vector<PhParticleSystem::Follower> born;
  _tail = 0.0;
  for (const Follow &each : followers) {
    PhParticlePlayback &playback = *each.playback;
    playback._state = _state;
    playback._position = _position;
    playback._sourceReady = true;
    if (!playback.take(each.particles))
      continue;
    PhParticleSystem::Follower &follower = born.emplace_back();
    follower.system = &playback._system;
    follower.emitter = playback._emitter;
    follower.event = each.event;
    follower.inherit = each.inherit;
    follower.splashFrom = each.splashFrom;
    follower.colored = each.colored;
    follower.followers = playback.lead(each.followers);
    const PhParticleSettings &settings = *playback._settings;
    _tail =
        std::max(_tail, std::max(settings.lifetime.x(), settings.lifetime.y()) +
                            settings.trail + playback._tail);
    // Held still, one that has to begin again needs all it is born of again.
    if (_state != PhPlaybackState::Playing && !playback._system.hasBegun())
      _system.clear();
  }
  return born;
}

void PhParticlePlayback::led(const std::vector<Follow> &followers,
                             PhGpuCommandBuffer *commands) {
  for (const Follow &each : followers) {
    each.playback->_failed =
        _failed || (each.particles && !each.playback->_system.link(commands));
    each.playback->led(each.followers, commands);
  }
}

void PhParticlePlayback::prepare(PhParticleResource *particles,
                                 const PhParticleSystem::Source &given,
                                 PhGpuCommandBuffer *commands,
                                 const std::vector<Follow> &followers) {
  PhParticleSystem::Source source = given;
  source.water.rateScale = _emitter.rateScale;
  source.water.speedScale = _emitter.speedScale;
  _emitter.places = source.kind == PhParticleSystem::Source::Kind::Water
                        ? source.water.count
                        : 0;
  // Held still, a source that has come is one the moment shown is born on.
  if (source.isReady() != _sourceReady) {
    _sourceReady = source.isReady();
    if (_state != PhPlaybackState::Playing)
      _system.clear();
  }
  const bool taken = take(particles);
  auto born = lead(followers);
  if (!taken) {
    for (const auto &each : born)
      each.system->clear();
    return;
  }
  _system.moveTo(_position, _emitter, std::move(born));
  _failed = !_system.prepare(source, commands) || !_system.link(commands);
  led(followers, commands);
}

bool PhParticlePlayback::show(PhParticleResource *particles,
                              const PhParticleSystem::State &state,
                              float later) {
  _hasAsset = particles != nullptr;
  if (!particles) {
    _system.clear();
    return false;
  }
  takeGraph(*particles);
  if (auto settings = particles->settings(); settings != _settings) {
    _settings = std::move(settings);
    _system.setSettings(_settings);
  }
  _failed = !_system.showState(state, later) || !_system.link();
  return !_failed;
}

void PhParticlePlayback::endShow() {
  _system.clear();
  // With room for as many as those say, not as many as were shown.
  _settings.reset();
  _failed = false;
}

bool PhParticlePlayback::takeGraph(const PhParticleResource &particles) {
  PhParticleSystem::Graph graph;
  graph.given = particles.graphInputs().given();
  graph.program = graph.given->program();
  const auto textures = static_cast<size_t>(
      std::ranges::count_if(graph.given->textures,
                            [](const auto &entry) {
                              return entry.second && entry.second->isGpuReady();
                            }) +
      std::ranges::count_if(graph.given->tables, [](const auto &entry) {
        return entry.second->gpuTexture() != nullptr;
      }));
  const auto asset = graph.given->graph.shared();
  _graphStatus = asset ? asset->status() : PhDiagnostic();
  if (graph.given == _graph.given && graph.program == _graph.program &&
      textures == _graphTextures)
    return false;
  _graph = std::move(graph);
  _graphTextures = textures;
  _system.setGraph(_graph);
  return true;
}

void PhParticlePlayback::draw(PhGpuCommandBuffer &commands,
                              const PhParticleSystem::View &view,
                              PhParticleResource *particles) {
  if (!particles)
    return;
  PhParticleSystem::Picture picture;
  const auto texture = particles->texture().shared();
  if (texture && texture->isGpuReady()) {
    picture.texture = texture->gpuTexture();
    picture.sampler = texture->gpuSampler();
    picture.premultiplied = texture->isPremultiplied();
  }
  _system.draw(commands, view, picture);
}

bool PhParticlePlayback::isLive() const {
  return _state == PhPlaybackState::Playing ||
         (_hasAsset && !_failed && _system.isBehind());
}

PhDiagnostic PhParticlePlayback::diagnostic() const {
  if (!_hasAsset)
    return PhDiagnostic::info("No particles to show: choose an asset.");
  if (_failed)
    return PhDiagnostic::error("The GPU could not run the particles.");
  if (!_sourceReady)
    return PhDiagnostic::warning(
        "Nothing at the source to send them out from.");
  if (_graphStatus.severity == PhSeverity::Error ||
      _graphStatus.severity == PhSeverity::Warning)
    return PhDiagnostic::warning("The particle graph: " + _graphStatus.message);
  if (_system.isOverflowing())
    return PhDiagnostic::warning(
        "More particles than the asset's Max Particles: the oldest go early.");
  switch (_state) {
  case PhPlaybackState::Playing:
    return PhDiagnostic::ok("Playing");
  case PhPlaybackState::Paused:
    return PhDiagnostic::info("Paused");
  case PhPlaybackState::Ended:
    return PhDiagnostic::info("Ended");
  case PhPlaybackState::Stopped:
    break;
  }
  return PhDiagnostic::info("Stopped");
}

void PhParticlePlayback::release() { _system.release(); }

void PhParticlePlayback::play() {
  if (_state == PhPlaybackState::Ended)
    seek(0.0);
  _state = PhPlaybackState::Playing;
}

void PhParticlePlayback::pause() {
  if (_state == PhPlaybackState::Playing)
    _state = PhPlaybackState::Paused;
}

void PhParticlePlayback::stop() {
  _state = PhPlaybackState::Stopped;
  _position = 0.0;
}

void PhParticlePlayback::seek(double seconds) {
  _position = std::clamp(seconds, 0.0, end());
  // A moment asked for is a moment shown.
  if (_state == PhPlaybackState::Stopped || _state == PhPlaybackState::Ended)
    _state = PhPlaybackState::Paused;
}

double PhParticlePlayback::duration() const {
  return _emitter.loop || !_settings ? _emitter.duration : end();
}

void PhParticlePlayback::setRate(double rate) { _rate = std::max(0.0, rate); }

double PhParticlePlayback::end() const {
  if (_emitter.loop)
    return std::numeric_limits<double>::infinity();
  // The settings may not have been seen yet: then it cannot end.
  if (!_settings)
    return std::numeric_limits<double>::max();
  return _tail + _emitter.duration +
         std::max(_settings->lifetime.x(), _settings->lifetime.y()) +
         _settings->trail;
}
