#include "agent/PhAgentSignIn.hpp"

#include <ai/PhAiSignIn.hpp>

#include <QCoreApplication>
#include <QDesktopServices>
#include <QPointer>
#include <QUrl>
#include <thread>

namespace {
// Runs on the GUI thread, and only while `self` is alive.
template <typename F> void post(QPointer<PhAgentSignIn> self, F f) {
  QMetaObject::invokeMethod(
      QCoreApplication::instance(),
      [self = std::move(self), f = std::move(f)] {
        if (self)
          f(*self);
      },
      Qt::QueuedConnection);
}
} // namespace

PhAgentSignIn::PhAgentSignIn(QObject *parent) : QObject(parent) {}

PhAgentSignIn::~PhAgentSignIn() {
  if (_signIn)
    _signIn->cancel();
}

void PhAgentSignIn::setSignIn(std::shared_ptr<PhAiSignIn> signIn) {
  if (_signIn == signIn)
    return;
  if (_signIn)
    _signIn->cancel();
  _signIn = std::move(signIn);
}

// The threads hold the flow, not this object: a provider's CLI can take its
// time to answer, and the panel may be gone by then.
void PhAgentSignIn::checkStatus() {
  if (!_signIn) {
    emit statusChanged(true, QString());
    return;
  }
  std::thread([flow = _signIn, self = QPointer(this)] {
    const auto status = flow->status();
    post(self, [status](PhAgentSignIn &signIn) {
      emit signIn.statusChanged(status.signedIn,
                                QString::fromStdString(status.detail));
    });
  }).detach();
}

void PhAgentSignIn::signIn() {
  if (!_signIn) {
    emit statusChanged(true, QString());
    return;
  }
  std::thread([flow = _signIn, self = QPointer(this)] {
    PhAiSignIn::Prompts prompts;
    prompts.openUrl = [self](const std::string &url) {
      post(self, [url](PhAgentSignIn &) {
        QDesktopServices::openUrl(QUrl(QString::fromStdString(url)));
      });
    };
    prompts.requestCode = [self] {
      post(self, [](PhAgentSignIn &signIn) { emit signIn.codeRequested(); });
    };
    flow->signIn(prompts);
    post(self, [](PhAgentSignIn &signIn) {
      emit signIn.finished();
      signIn.checkStatus();
    });
  }).detach();
}

void PhAgentSignIn::submitCode(const QString &code) {
  if (_signIn)
    _signIn->submitCode(code.toStdString());
}
