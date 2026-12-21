#include "dreamProvider.hpp"
#include <QFutureWatcher>
#include <QPromise>

namespace lyra::desktop {
DreamProvider::DreamProvider(ModelSpec model)
    : original(std::move(model)), binding(original.Provider) {
  generate = dispatch;
}

DreamProvider::~DreamProvider() {
  if (active.isRunning())
    active.cancel();
}

ModelSpec DreamProvider::workerModel() const {
  ModelSpec model{original.id,
                  original.name,
                  *this,
                  original.capabilities,
                  original.context_window,
                  original.max_output_tokens,
                  original.providerId};
  // Dream consumes terminal output only. Stream aggregation runs on the owner.
  model.capabilities.streaming = false;
  return model;
}

QFuture<LLMOutput> DreamProvider::dispatch(const Provider &provider,
                                           const ModelSpec &,
                                           const LLMRequest &request,
                                           GlobalContext &global) {
  auto &bridge = static_cast<const DreamProvider &>(provider);
  auto promise = std::make_shared<QPromise<LLMOutput>>();
  promise->start();
  auto future = promise->future();
  QMetaObject::invokeMethod(
      &bridge.receiver,
      [&bridge, &global, request, promise] {
        if (promise->isCanceled())
          return;
        try {
          const auto &model = bridge.original;
          const auto &source = model.Provider;
          const bool stream =
              model.capabilities.streaming &&
              source.generate_stream != fallback::generateStream;
          auto generate = stream ? fallback::generate : source.generate;
          bridge.active = generate(source, model, request, global);
          auto *reply = new QFutureWatcher<LLMOutput>(&bridge.receiver);
          auto *cancel = new QFutureWatcher<LLMOutput>(reply);
          QObject::connect(cancel, &QFutureWatcher<LLMOutput>::canceled, reply,
                           [reply] {
                             reply->cancel();
                             reply->deleteLater();
                           });
          QObject::connect(reply, &QFutureWatcher<LLMOutput>::finished, reply,
                           [reply, promise] {
                             reply->deleteLater();
                             try {
                               auto result = reply->future();
                               result.waitForFinished();
                               if (!result.isCanceled() && result.resultCount())
                                 promise->addResult(result.result());
                             } catch (...) {
                               promise->setException(std::current_exception());
                             }
                             promise->finish();
                           });
          reply->setFuture(bridge.active);
          cancel->setFuture(promise->future());
        } catch (...) {
          promise->setException(std::current_exception());
          promise->finish();
        }
      },
      Qt::QueuedConnection);
  return future;
}
} // namespace lyra::desktop
