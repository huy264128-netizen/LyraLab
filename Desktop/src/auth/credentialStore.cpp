#include "credentialStore.hpp"
#include <QPromise>
#include <qt6keychain/keychain.h>

namespace lyra::desktop {
namespace {
const auto service = QStringLiteral("LyraLab");

template <typename Job> auto run(Job *job, const std::string &key) {
  constexpr bool reading = std::is_same_v<Job, QKeychain::ReadPasswordJob>;
  using Result = std::conditional_t<reading, QByteArray, bool>;
  auto promise = std::make_shared<QPromise<Result>>();
  promise->start();
  auto future = promise->future();
  job->setKey(QString::fromUtf8(key));
  job->setInsecureFallback(false);
  QObject::connect(job, &QKeychain::Job::finished, job, [job, promise] {
    const bool missing = job->error() == QKeychain::EntryNotFound &&
                         !std::is_same_v<Job, QKeychain::WritePasswordJob>;
    if (job->error() != QKeychain::NoError && !missing)
      promise->setException(std::make_exception_ptr(CredentialError{}));
    else if constexpr (reading)
      promise->addResult(missing ? QByteArray{} : job->binaryData());
    else
      promise->addResult(true);
    promise->finish();
  });
  job->start();
  return future;
}
} // namespace

QFuture<QByteArray> CredentialStoreImpl::read(std::string key) {
  return run(new QKeychain::ReadPasswordJob(service), key);
}

QFuture<bool> CredentialStoreImpl::write(std::string key, QByteArray value) {
  if (value.isEmpty())
    return run(new QKeychain::DeletePasswordJob(service), key);
  auto *job = new QKeychain::WritePasswordJob(service);
  job->setBinaryData(value);
  return run(job, key);
}
} // namespace lyra::desktop
