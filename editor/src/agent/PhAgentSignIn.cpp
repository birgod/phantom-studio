#include "agent/PhAgentSignIn.hpp"

#include "PhEditor.hpp"
#include <PhEngine.hpp>
#include <ai/PhAiProvider.hpp>
#include <ai/PhAiSignIn.hpp>
#include <core/PhProviderServer.hpp>

#include <QDesktopServices>
#include <QUrl>

namespace {
// Calls `ask` with the provider's flow, held for the call. False when there is
// no such provider, or it needs no sign-in.
template <typename F>
bool withSignIn(const std::string &name, std::stop_token stop, F ask) {
  auto *providers = PhEditor::engine().findSubsystem<PhProviderServer>();
  if (!providers || name.empty())
    return false;
  const auto provider = providers->lease<PhAiProvider>(name);
  const auto signIn = provider ? provider->signIn() : nullptr;
  if (!signIn)
    return false;
  const PhProviderCallStop halt(provider.going(), std::move(stop));
  ask(*signIn, halt.token());
  return true;
}
} // namespace

PhAgentSignIn::PhAgentSignIn(QObject *parent) : QObject(parent) {}

PhAgentSignIn::~PhAgentSignIn() = default;

void PhAgentSignIn::setProvider(const QString &name) {
  if (_provider == name.toStdString())
    return;
  _status = {};
  _login = {};
  _provider = name.toStdString();
}

bool PhAgentSignIn::needed() const {
  return withSignIn(_provider, {},
                    [](PhAiSignIn &, const std::stop_token &) {});
}

void PhAgentSignIn::checkStatus() {
  if (!needed()) {
    emit statusChanged(true, QString());
    return;
  }
  _status = std::jthread([this, name = _provider](std::stop_token stop) {
    withSignIn(name, stop, [this](PhAiSignIn &flow, std::stop_token halt) {
      const auto status = flow.status(halt);
      if (halt.stop_requested())
        return; // cut short: it is no answer
      QMetaObject::invokeMethod(
          this,
          [this, status] {
            emit statusChanged(status.signedIn,
                               QString::fromStdString(status.detail));
          },
          Qt::QueuedConnection);
    });
  });
}

void PhAgentSignIn::signIn() {
  if (!needed()) {
    emit statusChanged(true, QString());
    return;
  }
  _login = std::jthread([this, name = _provider](std::stop_token stop) {
    PhAiSignIn::Prompts prompts;
    prompts.openUrl = [this](const std::string &url) {
      QMetaObject::invokeMethod(
          this,
          [url] {
            QDesktopServices::openUrl(QUrl(QString::fromStdString(url)));
          },
          Qt::QueuedConnection);
    };
    prompts.requestCode = [this] {
      QMetaObject::invokeMethod(
          this, [this] { emit codeRequested(); }, Qt::QueuedConnection);
    };
    withSignIn(name, stop, [&prompts](PhAiSignIn &flow, std::stop_token halt) {
      flow.signIn(prompts, std::move(halt));
    });
    QMetaObject::invokeMethod(
        this,
        [this] {
          emit finished();
          checkStatus();
        },
        Qt::QueuedConnection);
  });
}

void PhAgentSignIn::submitCode(const QString &code) {
  withSignIn(_provider, {}, [&code](PhAiSignIn &flow, const std::stop_token &) {
    flow.submitCode(code.toStdString());
  });
}
