#include <LyraLab/extension.h>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

#if defined(EXT_BAD_ABI)
LYRA_EXTERN_C LYRA_EXPORT const LyraExtensionV1 *LYRA_CALL
lyra_extension_query(uint32_t) {
  static const LyraExtensionV1 invalid{sizeof(LyraExtensionV1), 2};
  return &invalid;
}
#elif defined(EXT_BAD_INIT)
constexpr LyraInitV1 bad[]{LYRA_INIT(nullptr)};
LYRA_EXTENSION_WITH_INIT_V1("{}", bad, nullptr, nullptr)
#else
namespace {
struct Trace {
  std::string order;
  int calls = 0;
};

int32_t LYRA_CALL record(LyraInitContextV1 *context) {
  if (context->structSize < sizeof(*context) ||
      context->abiVersion != LYRA_EXTENSION_ABI_V1)
    return LYRA_ERROR;
  if (!context->state)
    context->state = new Trace;
  auto &trace = *static_cast<Trace *>(context->state);
  trace.order += std::to_string(context->index);
  if (auto *file = std::fopen("lifecycle.txt", "ab")) {
    std::fputc('i', file);
    std::fclose(file);
  }
#ifdef EXT_FAIL_INIT
  if (context->id == -1)
    return LYRA_ERROR;
#endif
  return LYRA_OK;
}

void LYRA_CALL shutdownExtension(void *state) {
  auto *trace = static_cast<Trace *>(state);
  if (auto *file = std::fopen("lifecycle.txt", "ab")) {
    std::fprintf(file, "/shutdown/%s", trace ? trace->order.c_str() : "null");
    std::fclose(file);
  }
  delete trace;
}

int32_t LYRA_CALL report(const LyraHostV1 *host, const LyraCallV1 *call) {
  auto &trace = *static_cast<Trace *>(host->state);
  const LyraStringView key = LYRA_LITERAL("text");
  LyraStringView value{};
  if (call->kind != LYRA_CALL_TOOL ||
      !host->readString(host->context, key, &value))
    return LYRA_ERROR;
  std::string text(value.data, value.size);
  if (text == "stop")
    std::_Exit(8);
  if (text == "slow")
    std::this_thread::sleep_for(std::chrono::seconds(5));
  if (text == "invalid") {
    host->writeResult(host->context, {"\xff", 1});
    return LYRA_OK;
  }
  if (text == "missing")
    return LYRA_OK;
  if (text == "oversized") {
    const std::string big(LYRA_MAX_RESULT_BYTES + 1, 'x');
    host->writeResult(host->context, {big.data(), uint32_t(big.size())});
    return LYRA_OK;
  }
  const auto result =
      trace.order + "/" + std::to_string(++trace.calls) + "/" + text;
  const LyraStringView answer{result.c_str(), uint32_t(result.size())};
  host->writeResult(host->context, answer);
  if (text == "duplicate")
    host->writeResult(host->context, answer);
  return text == "error" ? LYRA_ERROR : LYRA_OK;
}

#ifdef EXT_FAIL_INIT
constexpr LyraInitV1 inits[]{LYRA_INIT_AT(-1, record), LYRA_INIT(record)};
#else
constexpr LyraInitV1 inits[]{LYRA_INIT(record), LYRA_INIT_AT(INT32_MAX, record),
                             LYRA_INIT_AT(-2, record), LYRA_INIT_AT(0, record),
                             LYRA_INIT_AT(INT32_MIN, record)};
#endif
constexpr char manifest[] =
    "{\"id\":\"" EXT_ID "\",\"name\":\"Init fixture\",\"version\":\"1\","
    R"("description":"Reports the original init indices.",
       "tools":[{"name":"trace","description":"Get the activation order.",
       "parameters":{"type":"object","properties":{"text":{"type":"string"}},
       "required":["text"],"additionalProperties":false}}]})";
} // namespace
LYRA_EXTENSION_WITH_INIT_V1(manifest, inits, report, shutdownExtension)
#endif
