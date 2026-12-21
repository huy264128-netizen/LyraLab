#pragma once

#include <qt_windows.h>
#include <utility>
#include <wrl/client.h>

namespace lyra::desktop::browser {

using Microsoft::WRL::ComPtr;

// MinGW ships ComPtr but not WRL's Callback helper. WebView2 calls Invoke on
// the UI thread. Use the SDK's IID constants instead of MSVC's __uuidof.
template <typename Interface, const IID &Id, typename F, typename Signature>
class Callback;

template <typename Interface, const IID &Id, typename F, typename... Args>
class Callback<Interface, Id, F,
               HRESULT (STDMETHODCALLTYPE Interface::*)(Args...)>
    final : public Interface {
public:
  explicit Callback(F fn) : fn(std::move(fn)) {}
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
    if (!out)
      return E_POINTER;
    *out = nullptr;
    if (id != IID_IUnknown && id != Id)
      return E_NOINTERFACE;
    *out = static_cast<Interface *>(this);
    AddRef();
    return S_OK;
  }
  ULONG STDMETHODCALLTYPE AddRef() override {
    return InterlockedIncrement(&refs);
  }
  ULONG STDMETHODCALLTYPE Release() override {
    const auto count = InterlockedDecrement(&refs);
    if (!count)
      delete this;
    return count;
  }
  HRESULT STDMETHODCALLTYPE Invoke(Args... args) override {
    try {
      fn(args...);
      return S_OK;
    } catch (...) {
      return E_FAIL;
    }
  }

private:
  LONG refs = 1;
  F fn;
};

template <typename Interface, const IID &Id, typename F>
ComPtr<Interface> callback(F fn) {
  ComPtr<Interface> result;
  result.Attach(new Callback<Interface, Id, F, decltype(&Interface::Invoke)>(
      std::move(fn)));
  return result;
}

} // namespace lyra::desktop::browser
