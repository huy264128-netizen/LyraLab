#include "io/stdio.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <QUuid>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <io.h>
#include <shellapi.h>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace lyra::helper {
namespace {

struct UniqueHandle {
  HANDLE handle = INVALID_HANDLE_VALUE;

  UniqueHandle() = default;
  explicit UniqueHandle(HANDLE value) : handle(value) {}
  ~UniqueHandle() { reset(); }
  UniqueHandle(const UniqueHandle &) = delete;
  UniqueHandle &operator=(const UniqueHandle &) = delete;

  void reset(HANDLE value = INVALID_HANDLE_VALUE) {
    if (handle != INVALID_HANDLE_VALUE && handle != nullptr)
      CloseHandle(handle);
    handle = value;
  }

  explicit operator bool() const noexcept {
    return handle != INVALID_HANDLE_VALUE && handle != nullptr;
  }
};

std::wstring utf8ToWide(std::string_view text) {
  if (text.empty())
    return {};
  const int size = MultiByteToWideChar(
      CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
  if (size <= 0)
    return {};
  std::wstring result(static_cast<std::size_t>(size), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                      result.data(), size);
  return result;
}

std::wstring currentExecutablePath() {
  std::wstring buffer(MAX_PATH, L'\0');
  for (;;) {
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(),
                                            static_cast<DWORD>(buffer.size()));
    if (length == 0)
      return {};
    if (length < buffer.size()) {
      buffer.resize(length);
      return buffer;
    }
    buffer.resize(buffer.size() * 2);
  }
}

bool waitForPipeClient(HANDLE pipe, HANDLE childProcess) {
  UniqueHandle event{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
  if (!event)
    return false;

  OVERLAPPED overlapped{};
  overlapped.hEvent = event.handle;
  if (ConnectNamedPipe(pipe, &overlapped))
    return true;

  const DWORD err = GetLastError();
  if (err == ERROR_PIPE_CONNECTED)
    return true;
  if (err != ERROR_IO_PENDING)
    return false;

  HANDLE handles[2] = {event.handle, childProcess};
  const DWORD waited = WaitForMultipleObjects(2, handles, FALSE, 60000);
  if (waited != WAIT_OBJECT_0) {
    CancelIo(pipe);
    return false;
  }
  DWORD transferred = 0;
  return GetOverlappedResult(pipe, &overlapped, &transferred, FALSE) != FALSE;
}

bool writeAllOverlapped(HANDLE pipe, const char *data, std::size_t size,
                        HANDLE event) {
  std::size_t offset = 0;
  while (offset < size) {
    ResetEvent(event);
    OVERLAPPED overlapped{};
    overlapped.hEvent = event;
    const DWORD chunk = static_cast<DWORD>(size - offset);
    DWORD written = 0;
    if (!WriteFile(pipe, data + offset, chunk, &written, &overlapped)) {
      if (GetLastError() != ERROR_IO_PENDING)
        return false;
      if (!GetOverlappedResult(pipe, &overlapped, &written, TRUE))
        return false;
    }
    if (written == 0)
      return false;
    offset += written;
  }
  return true;
}

bool readOverlapped(HANDLE pipe, char *data, std::size_t capacity,
                    DWORD &bytesRead, HANDLE event) {
  ResetEvent(event);
  OVERLAPPED overlapped{};
  overlapped.hEvent = event;
  if (ReadFile(pipe, data, static_cast<DWORD>(capacity), &bytesRead,
               &overlapped))
    return bytesRead > 0;
  const DWORD err = GetLastError();
  if (err != ERROR_IO_PENDING)
    return false;
  if (!GetOverlappedResult(pipe, &overlapped, &bytesRead, TRUE))
    return false;
  return bytesRead > 0;
}

int runWindowsElevationBridge() {
  const auto inputFd = _fileno(stdin);
  const auto outputFd = _fileno(stdout);
  if (inputFd < 0 || outputFd < 0)
    return 1;
  if (_setmode(inputFd, _O_BINARY) == -1 || _setmode(outputFd, _O_BINARY) == -1)
    return 1;

  const auto exePath = currentExecutablePath();
  if (exePath.empty())
    return 1;

  const auto token = QUuid::createUuid().toString(QUuid::Id128).toStdWString();
  const std::wstring pipeInName =
      L"\\\\.\\pipe\\LyraLabHelper-" + token + L"-in";
  const std::wstring pipeOutName =
      L"\\\\.\\pipe\\LyraLabHelper-" + token + L"-out";

  UniqueHandle pipeIn{
      CreateNamedPipeW(pipeInName.c_str(),
                       PIPE_ACCESS_OUTBOUND | FILE_FLAG_FIRST_PIPE_INSTANCE |
                           FILE_FLAG_OVERLAPPED,
                       PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                       1, 65536, 65536, 0, nullptr)};
  UniqueHandle pipeOut{
      CreateNamedPipeW(pipeOutName.c_str(),
                       PIPE_ACCESS_INBOUND | FILE_FLAG_FIRST_PIPE_INSTANCE |
                           FILE_FLAG_OVERLAPPED,
                       PIPE_TYPE_BYTE | PIPE_WAIT | PIPE_REJECT_REMOTE_CLIENTS,
                       1, 65536, 65536, 0, nullptr)};
  if (!pipeIn || !pipeOut)
    return 1;

  const std::wstring params =
      L"--pipe-in " + pipeInName + L" --pipe-out " + pipeOutName;

  SHELLEXECUTEINFOW sei{};
  sei.cbSize = sizeof(sei);
  sei.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
  sei.lpVerb = L"runas";
  sei.lpFile = exePath.c_str();
  sei.lpParameters = params.c_str();
  sei.nShow = SW_HIDE;

  if (!ShellExecuteExW(&sei) || sei.hProcess == nullptr)
    return 1;
  UniqueHandle childProcess{sei.hProcess};

  if (!waitForPipeClient(pipeIn.handle, childProcess.handle) ||
      !waitForPipeClient(pipeOut.handle, childProcess.handle)) {
    TerminateProcess(childProcess.handle, 1);
    return 1;
  }

  std::thread toChild([&] {
    UniqueHandle event{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    if (!event)
      return;
    std::array<char, 16384> buffer;
    for (;;) {
      int count;
      do {
        count =
            _read(inputFd, buffer.data(), static_cast<unsigned>(buffer.size()));
      } while (count < 0 && errno == EINTR);
      if (count <= 0)
        break;
      if (!writeAllOverlapped(pipeIn.handle, buffer.data(),
                              static_cast<std::size_t>(count), event.handle))
        break;
    }
    FlushFileBuffers(pipeIn.handle);
    DisconnectNamedPipe(pipeIn.handle);
    pipeIn.reset();
  });

  std::thread fromChild([&] {
    UniqueHandle event{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    if (!event)
      return;
    std::array<char, 16384> buffer;
    for (;;) {
      DWORD bytesRead = 0;
      if (!readOverlapped(pipeOut.handle, buffer.data(), buffer.size(),
                          bytesRead, event.handle))
        break;
      std::size_t offset = 0;
      while (offset < bytesRead) {
        const int written = _write(outputFd, buffer.data() + offset,
                                   static_cast<unsigned>(bytesRead - offset));
        if (written <= 0)
          return;
        offset += static_cast<std::size_t>(written);
      }
    }
  });

  toChild.join();
  fromChild.join();

  WaitForSingleObject(childProcess.handle, 5000);
  DWORD exitCode = 1;
  if (!GetExitCodeProcess(childProcess.handle, &exitCode))
    return 1;
  return static_cast<int>(exitCode);
}

} // namespace

std::optional<int> runElevationBridgeIfRequested(int argc, char **argv) {
  for (int i = 1; i < argc; ++i) {
    if (std::string_view{argv[i]} == "--elevate")
      return runWindowsElevationBridge();
  }
  return std::nullopt;
}

std::optional<StdioHandles> openStdio(int argc, char **argv) {
  std::string_view pipeInArg;
  std::string_view pipeOutArg;
  for (int i = 1; i + 1 < argc; ++i) {
    const std::string_view arg{argv[i]};
    if (arg == "--pipe-in") {
      pipeInArg = argv[++i];
    } else if (arg == "--pipe-out") {
      pipeOutArg = argv[++i];
    }
  }

  if (!pipeInArg.empty() || !pipeOutArg.empty()) {
    if (pipeInArg.empty() || pipeOutArg.empty())
      return std::nullopt;
    const auto inName = utf8ToWide(pipeInArg);
    const auto outName = utf8ToWide(pipeOutArg);
    HANDLE hIn = CreateFileW(inName.c_str(), GENERIC_READ, 0, nullptr,
                             OPEN_EXISTING, 0, nullptr);
    if (hIn == INVALID_HANDLE_VALUE)
      return std::nullopt;
    HANDLE hOut = CreateFileW(outName.c_str(), GENERIC_WRITE, 0, nullptr,
                              OPEN_EXISTING, 0, nullptr);
    if (hOut == INVALID_HANDLE_VALUE) {
      CloseHandle(hIn);
      return std::nullopt;
    }
    const int inputFd =
        _open_osfhandle(reinterpret_cast<intptr_t>(hIn), _O_RDONLY | _O_BINARY);
    if (inputFd < 0) {
      CloseHandle(hIn);
      CloseHandle(hOut);
      return std::nullopt;
    }
    const int outputFd = _open_osfhandle(reinterpret_cast<intptr_t>(hOut),
                                         _O_WRONLY | _O_BINARY);
    if (outputFd < 0) {
      _close(inputFd);
      CloseHandle(hOut);
      return std::nullopt;
    }
    return StdioHandles{inputFd, outputFd};
  }

  const auto inputFd = _fileno(stdin);
  const auto outputFd = _fileno(stdout);
  if (inputFd < 0 || outputFd < 0)
    return std::nullopt;
  if (_setmode(inputFd, _O_BINARY) == -1 || _setmode(outputFd, _O_BINARY) == -1)
    return std::nullopt;
  return StdioHandles{inputFd, outputFd};
}

qsizetype readPending(RpcTransport &transport, int fd) {
  auto destination = transport.prepareRead();
  qsizetype count;
  do {
    count = _read(fd, destination.data(),
                  static_cast<unsigned>(destination.size()));
  } while (count < 0 && errno == EINTR);
  transport.commitRead(count > 0 ? static_cast<std::size_t>(count) : 0);
  return count;
}

bool sendPending(RpcTransport &transport, QFile &output) {
  return transport.writeTo(output);
}

} // namespace lyra::helper
