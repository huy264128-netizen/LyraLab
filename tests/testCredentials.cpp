#include "testCredentials.hpp"
#include <QPromise>
#include <QTimer>

namespace lyra::desktop {
namespace {
template <typename T> QFuture<T> complete(auto operation) {
  auto promise = std::make_shared<QPromise<T>>();
  promise->start();
  QTimer::singleShot(0, [promise, operation] {
    if (testCredentials::denied)
      promise->setException(std::make_exception_ptr(CredentialError{}));
    else
      promise->addResult(operation());
    promise->finish();
  });
  return promise->future();
}
} // namespace

QFuture<QByteArray> CredentialStoreImpl::read(std::string key) {
  return complete<QByteArray>([key] {
    const auto &entries = testCredentials::entries;
    return entries.contains(key) ? entries.at(key) : QByteArray{};
  });
}

QFuture<bool> CredentialStoreImpl::write(std::string key, QByteArray value) {
  return complete<bool>([key, value] {
    if (value.isEmpty())
      testCredentials::entries.erase(key);
    else
      testCredentials::entries[key] = value;
    return true;
  });
}
} // namespace lyra::desktop
