# Repository Guidelines

## Project Structure & Module Organization

LyraLab is a Qt 6 and C++26 desktop agent experiment built with CMake.

- `General/` contains the shared static library for message encoding and protocol handling. Public module headers live in `General/include/LyraLab/` under the `lyra` namespace. `General/include/GenericDefines.hpp` provides compile-time environment information under the `platform` namespace.
- `Desktop/src/` contains the Qt Widgets application (`app/` and `helper/{win,linux,android}/`) and manages the Helper subprocess through `QProcess`. `Desktop/android/` holds Android manifest template assets.
- `Desktop/src/dream/` and `Desktop/src/memory/` implement [Dreaming and cross-session memory](docs/dreaming.md).
- `Helper/src/` contains the Qt Core console application (`io/{win,linux,android}/`), which currently supports `ping`.
- `cmake/` contains the Android toolchain wrapper (`cmake/toolchains/android.cmake`) and install/CPack split-packaging rules (`cmake/Packaging.cmake`).
- `tests/` contains standalone C++ test executables registered with CTest. Keep implementation files and private headers in each module's `src/` directory.
- `docs/` contains developer documentation on architecture, build configuration, platform rules, protocol, and development conventions. Update the relevant document when changing these interfaces or conventions. The documentation index is in `README.md`.

## Build, Test, and Development Commands

Use a C++26 compiler with reflection support, Qt 6, CMake, and Ninja. The documented environment uses GCC 16, CMake 4.5, and Qt 6.12.

- `cmake -S . -B build -G Ninja` configures the project.
- `cmake --build build` builds libraries, applications, and enabled tests.
- `ctest --test-dir build --output-on-failure` runs tests.
- `./build/bin/LyraLab` launches the desktop application.

Pass `-DLYRALAB_BUILD_DESKTOP=OFF` at configuration time for a Helper-only build without Qt Widgets. MaoTL defaults to `../MaoTL` with a pinned FetchContent fallback. Override its location using `-DLYRALAB_MAOTL_DIR=/path/to/MaoTL`. Configure before starting clangd so `build/compile_commands.json` exists.

## Coding Style & Naming Conventions

Use the LLVM C++ formatting style configured in `.clang-format`, with `PascalCase` types and `lowerCamelCase` functions and variables. Use Qt types for Qt-facing APIs and module-local helpers where appropriate. For strings, use `QString` for display/UI text and UTF-8 `std::string` for everything else (internal logic, data models, protocol/RPC payloads, etc.), converting at the display boundary (`QString::fromUtf8` / `toUtf8`). Keep CMake targets and dependencies explicit.

All three modules discover C++ sources and private headers recursively under `src/` and add their own `src/` as a private include directory. Supported target platforms are declared in `LYRALAB_SUPPORTED_PLATFORMS` (`win`, `linux`, `android`). Directory components named `win`, `linux`, and `android` are included only when targeting the matching platform. Put substantial platform-specific implementations in these directories at any depth. Use small conditional compilation blocks with platform macros for minor platform differences.

Keep install and CPack packaging split into `desktop` and `helper` components via `cmake/Packaging.cmake`. On Android, stage `Helper` under `libs/<abi>/libLyraLabHelper.so` in the package source directory rather than `QT_ANDROID_EXTRA_LIBS`.

Preserve the length-prefixed MaoTL binary RPC interface. Reserve stdout for protocol messages and stderr for diagnostics. Maintain request IDs and the 65,536-byte frame limit.

## MaoTL Reflectable Types

Use MaoTL reflection as a project-wide extension mechanism. Prefer reflectable business operation entry points when designing extensible components so plugins can install hooks without changing their callers.

For every class or struct that is used through `maotl::reflectable`, declare a named `using` alias immediately after its underlying declaration. Expose and use the alias as the actual business type in object declarations, members, parameters, return types, and containers. Invoke hookable operations through the wrapper's generated proxies in normal application code. Keep the underlying type available for implementation and intentional direct calls. Preserve any explicit MaoTL reflection name used by existing hooks. Define hookable operations directly on the underlying type with distinct method names and explicit parameters to ensure MaoTL generates their proxies.

Keep data-only records and framework-managed objects on their native types. When callers require a virtual interface, a public value type's existing constructors, or a forward-declarable type shared by mutually dependent reflected classes, use a small facade that owns the reflected alias and forwards its public business operations through the wrapper. A facade implementing an interface must also remain the object referenced by downstream callers so their calls reach the wrapper.

```cpp
struct ServiceImpl {
  void start();
};

using Service = maotl::reflectable<ServiceImpl, "Service">;
```

## Qt Views and MaoTL Dispatch

Keep Qt internal controls (widgets, layouts, native signals, and Qt built-in methods) on Qt's native types rather than wrapping individual `QWidget` subclasses in `maotl::reflectable`. Store each view's widget pointers and hookable handlers in a plain struct such as `MainWindowElements` or `ChatElements`. Declare the corresponding reflected alias after the struct and store only that owning wrapper as a view member:

```cpp
struct ChatElements {
    QPushButton *send = nullptr;
    void onSend();
};

using ReflectedChatElements = maotl::reflectable<ChatElements>;

class ChatView : public QWidget {
    ReflectedChatElements reflected{};
};
```

Extract the underlying instance locally inside setup/layout functions with `auto &ui = reflected.wrapped_object();` to construct widgets and attach them to layouts. Qt parents own child widgets; store non-owning pointers for fixed controls and `QPointer<T>` for controls that may be destroyed independently. Declare any `QObject` members referenced by `Elements` before `reflected`.

Keep hookable slot methods non-overloaded and without default arguments on the `Elements` struct. For `QObject::connect`, use the native Qt signal pointer, pass the view (`this`) as the context object, and dispatch slots through `reflected` (via a lambda when adapting signatures, or directly passing `reflected.onFinished` when signatures match):

```cpp
connect(ui.send, &QPushButton::clicked, this, [this] {
    reflected.onSend();
});
```

Calling `reflected.wrapped_object().onSend()` invokes the original implementation directly; use that path only when intentionally bypassing hooks.

## Agent Tools

- Define project tools as free functions with the exact `lyra::ToolFunction` signature (`void(lyra::desktop::ToolCall, lyra::ToolOutputCallback, lyra::ToolContext &)`), in a functional namespace such as `tools::memory` (lookup) or `tools::memoryNotes` (remember and forget). Keep role-specific additions in `tools::chat`, `tools::dream`, or `tools::shared`. Make annotated declarations visible from `Desktop/src/tool/tools.hpp`. Use `lyra::toolsFrom<...>()` for C++26 namespace discovery. In `tool_reg.cpp`, use `lyra::mergeTools(...)` to compose independent vectors from reflected groups, presets, or runtime plugins. Use `lyra::chatTools()` or `lyra::dreamTools()` for built-in catalogs. Legacy direct members of `tools` remain foreground-only. Each factory returns a new `std::vector<tool>`. `mergeTools` borrows groups by const reference and copy-constructs their tools into one preallocated vector. Move the final vector into the Agent. Agent validates the final tool names. Use `ToolMeta` for the model-facing name, description, and JSON parameter schema. Annotate internal helpers with `ToolIgnore` when they have the same signature. Prefer automatic registration for built-in project tools.
- Ordinary tools may use synchronous computation, Qt asynchronous I/O, or callbacks from a worker thread. The Agent remains in `WaitingTools` until their results arrive. To decouple tool execution from inference, declare a wrapper constant in the desired tool namespace using `lyra::async<&implementation>`. Annotate the underlying function with `ToolIgnore` if only the async wrapper should be exposed. Give the wrapper its own `ToolMeta`. Preserve the same ordinary function signature and avoid adding per-tool execution mode flags.

```cpp
namespace tools::chat {
[[=lyra::ToolIgnore{}]]
inline void echo(lyra::desktop::ToolCall input,
                 lyra::ToolOutputCallback output, lyra::ToolContext &) {
  output({.content = {{std::move(input.arguments)}}});
}

[[=lyra::ToolMeta{.name = "echo", .description = "Echo the JSON arguments"}]]
inline constexpr auto echoAsync = lyra::async<&echo>;
}
```

- Context ownership follows the single chain `ToolContext -> Agent -> session -> GlobalContext`: `GlobalContext` owns cross-session services (such as `ResourceManager` and `MemoryStore`), `session` binds `GlobalContext &` and owns `SessionContext` plus its `Agent` instances, `Agent` permanently binds its owning `session &`, and `ToolContext` carries the calling `Agent &` plus per-invocation metadata (`round`, triggering assistant `messageId`, and optional `taskId`) with inline accessors up the chain (`agentId()`, `currentSession()`, `sessionId()`, `sessionContext()`, `global()`, `resources()`, `memory()`).
- The Agent allocates an opaque `task_id` handle for an async tool and acknowledges its original ToolCall immediately. The wrapper queues the actual invocation on the owning Qt event loop. Offload blocking computation or I/O explicitly when needed, keep Session and Qt access on their owning thread, and preserve Session lifetime until actual completion.
- `wait({"id":"task-…"})` and `yield({})` are reserved Agent control tools. `wait` consumes the specified handle, while `yield` consumes the earliest completed task. Both can enter `Yielding`, both consume each result at most once, and user input interrupts the wait without cancelling its underlying task. Preserve the original ToolCall/result pairs and async result ordering across model rounds and Session snapshots.
- Use `lyra::tool` and its reflected `execute_tool()` proxy for actual invocations, including queued async invocations. `ToolResultEmitter` posts completion events to the Agent thread, where reflected `Agent::dispatch()` processes them. Tool implementations own UTF-8 JSON argument parsing, validation, and result serialization. Complete through the callback exactly once on every success or failure path, set `isError` for errors, and catch exceptions inside asynchronous continuations. The execution proxy normalizes the original call ID and tool name and deduplicates completion callbacks. Import local output resources into the shared resource store before returning attachments.
- Preserve per-invocation result routing. Each `ToolResultEmitter` belongs to the initiating Agent's `AgentNotifications`, and its callback connection captures that Agent and the original `AgentRound`. Ordinary completion events are matched by run ID, round ID, and call ID. Async completion events additionally match their task handle. `ToolResult` itself has only the call ID and tool name for correlation, so retain the initiating Agent in the routing context.
- For registration, async control, or snapshot changes, run `tool_registry`, `agent_state`, and `session_resume` regression tests. See [Agent Tool development](docs/development.md#agent-tool-开发) and the [Agent state machine](docs/architecture.md#agent-推理状态机).

## Testing Guidelines

Register standalone test programs in `tests/CMakeLists.txt` using descriptive CTest names such as `stdio_ping` and `maotl_reflection`. Return nonzero on failure. Add regression coverage for changes to protocol handling and reflection. Run CTest before submitting changes, including Helper-only coverage when relevant.

## Commit & Pull Request Guidelines

Use concise, imperative commit summaries. Keep changes focused and describe their behavior, verification commands, and any dependency changes in pull requests. Link relevant issues and include screenshots for visible desktop changes. Keep generated build files and local CMake presets out of commits.
