#include "agent/types/providerTypes.hpp"
#include "context/globalContext.hpp"
#include <QFutureWatcher>
#include <QPromise>

namespace lyra::desktop {
std::shared_ptr<Provider> ownProvider(Provider provider) {
  // The UI handle requests retirement on last release. Agent bindings hold
  // the underlying allocation separately so they can finish using it.
  provider.usingRef = 0;
  provider.shouldDelete = false;
  auto storage = std::make_shared<Provider>(std::move(provider));
  storage->lifetime = storage;
  return {storage.get(), [storage](Provider *) mutable {
            storage->shouldDelete = true;
            storage.reset();
          }};
}

ProviderUse::ProviderUse(const Provider &provider)
    : provider(provider), keepAlive(provider.lifetime.lock()) {
  Q_ASSERT(!provider.shouldDelete);
  ++provider.usingRef;
}

ProviderUse::~ProviderUse() {
  Q_ASSERT(provider.usingRef);
  --provider.usingRef;
}
} // namespace lyra::desktop

namespace lyra::desktop::fallback {
namespace {

LLMError failure() {
  try {
    throw;
  } catch (const LLMException &e) {
    return e.error();
  } catch (const std::exception &e) {
    return {LLMErrorCode::Unknown, e.what()};
  } catch (...) {
    return {LLMErrorCode::Unknown, "Provider failed"};
  }
}

// Buffer one user turn for duplex, or adapt a single output future to signals.
// A real stream, if available, retains its own incremental output and cancel.
class BufferedStream final : public LLMStream {
public:
  BufferedStream(const Provider &provider, const ModelSpec &model,
                 const LLMRequest &request, QObject *parent, GlobalContext &ctx,
                 bool duplex)
      : LLMStream(parent), provider(provider),
        keepAlive(provider.lifetime.lock()), model(model), request(request),
        ctx(ctx), accepting(duplex) {}

  ~BufferedStream() override {
    if (watcher && !terminal)
      watcher->cancel();
  }

  void start() override {
    if (started || terminal)
      return;
    started = true;
    if (!accepting)
      submit();
  }

  void appendInput(LLMInputItem item) override {
    if (!accepting)
      return fail({LLMErrorCode::InvalidRequest, "Input is closed"});
    input.items.push_back(std::move(item));
  }

  void finishInput() override {
    if (!accepting)
      return fail({LLMErrorCode::InvalidRequest, "Input is closed"});
    accepting = false;
    request.input.messages.push_back(std::move(input));
    if (started)
      submit();
  }

  void cancel() override {
    if (terminal)
      return;
    stop();
    emit canceled();
  }

private:
  void stop() {
    terminal = true;
    if (watcher)
      watcher->cancel();
    if (stream) {
      stream->disconnect(this);
      stream->cancel();
    }
  }

  void fail(const LLMError &error) {
    if (terminal)
      return;
    stop();
    emit failed(error);
  }

  void submit() {
    try {
      if (provider.generate_stream != generateStream) {
        stream = provider.generate_stream(provider, model, request, this, ctx);
        if (!stream)
          throw std::runtime_error("Provider returned no stream");
        connect(stream, &LLMStream::textDelta, this, &LLMStream::textDelta);
        connect(stream, &LLMStream::reasoningDelta, this,
                &LLMStream::reasoningDelta);
        connect(stream, &LLMStream::toolCallStarted, this,
                &LLMStream::toolCallStarted);
        connect(stream, &LLMStream::toolCallDelta, this,
                &LLMStream::toolCallDelta);
        connect(stream, &LLMStream::toolCallFinished, this,
                &LLMStream::toolCallFinished);
        connect(stream, &LLMStream::usageUpdated, this,
                &LLMStream::usageUpdated);
        connect(stream, &LLMStream::finished, this,
                [this](const LLMOutput &out) {
                  terminal = true;
                  emit finished(out);
                });
        connect(stream, &LLMStream::failed, this,
                [this](const LLMError &error) {
                  terminal = true;
                  emit failed(error);
                });
        connect(stream, &LLMStream::canceled, this, [this] {
          terminal = true;
          emit canceled();
        });
        stream->start();
        return;
      }
      watcher = new QFutureWatcher<LLMOutput>(this);
      connect(watcher, &QFutureWatcher<LLMOutput>::finished, this, [this] {
        if (terminal)
          return;
        try {
          auto result = watcher->future();
          result.waitForFinished();
          if (result.isCanceled())
            return cancel();
          if (!result.resultCount())
            throw std::runtime_error("No model output");
          const auto output = result.result();
          if (!output.text.empty())
            emit textDelta(output.text);
          if (!terminal) {
            terminal = true;
            emit finished(output);
          }
        } catch (...) {
          fail(failure());
        }
      });
      watcher->setFuture(provider.generate(provider, model, request, ctx));
    } catch (...) {
      fail(failure());
    }
  }

  const Provider &provider;
  std::shared_ptr<const Provider> keepAlive;
  ModelSpec model;
  LLMRequest request;
  GlobalContext &ctx;
  LLMMessage input{Role::User, {}};
  bool accepting;
  bool started = false;
  bool terminal = false;
  QFutureWatcher<LLMOutput> *watcher = nullptr;
  LLMStream *stream = nullptr;
};
} // namespace

LLMStream *generateStream(const Provider &provider, const ModelSpec &model,
                          const LLMRequest &request, QObject *parent,
                          GlobalContext &ctx) {
  return new BufferedStream(provider, model, request, parent, ctx, false);
}

LLMStream *generateDuplex(const Provider &provider, const ModelSpec &model,
                          const LLMRequest &request, QObject *parent,
                          GlobalContext &ctx) {
  return new BufferedStream(provider, model, request, parent, ctx, true);
}

QFuture<LLMOutput> generate(const Provider &provider, const ModelSpec &model,
                            const LLMRequest &request, GlobalContext &ctx) {
  try {
    if (provider.generate_stream == generateStream)
      throw LLMException({LLMErrorCode::UnsupportedCapability,
                          "Provider has no generation function"});
    auto *stream =
        provider.generate_stream(provider, model, request, &ctx.network, ctx);
    if (!stream)
      throw std::runtime_error("Provider returned no stream");
    auto promise = std::make_shared<QPromise<LLMOutput>>();
    promise->start();
    auto future = promise->future();
    QObject::connect(stream, &LLMStream::finished, stream,
                     [stream, promise](const LLMOutput &output) {
                       promise->addResult(output);
                       promise->finish();
                       stream->deleteLater();
                     });
    QObject::connect(stream, &LLMStream::failed, stream,
                     [stream, promise](const LLMError &error) {
                       promise->setException(
                           std::make_exception_ptr(LLMException(error)));
                       promise->finish();
                       stream->deleteLater();
                     });
    QObject::connect(stream, &LLMStream::canceled, stream, [stream, promise] {
      promise->finish();
      stream->deleteLater();
    });
    auto *watcher = new QFutureWatcher<LLMOutput>(stream);
    QObject::connect(watcher, &QFutureWatcher<LLMOutput>::canceled, stream,
                     &LLMStream::cancel);
    watcher->setFuture(future);
    stream->start();
    return future;
  } catch (...) {
    return QtFuture::makeExceptionalFuture<LLMOutput>(
        std::make_exception_ptr(LLMException(failure())));
  }
}

QFuture<std::vector<ModelSpec>> getModels(const Provider &provider,
                                          GlobalContext &) {
  std::vector<ModelSpec> result;
  for (const auto &model : provider.models)
    result.push_back(
        {model.id,
         model.name.isEmpty() ? QString::fromUtf8(model.id) : model.name,
         provider, model.capabilities, model.contextWindow,
         model.maxOutputTokens, provider.id});
  return QtFuture::makeReadyValueFuture(std::move(result));
}

QFuture<ResourceInput> upload(const Provider &, const types::resource &resource,
                              GlobalContext &) {
  return QtFuture::makeReadyValueFuture(
      ResourceInput{std::make_shared<const types::resource>(resource)});
}
} // namespace lyra::desktop::fallback
