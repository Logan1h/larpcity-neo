#include "larp/gpu/byteviews.h"

#include <windows.h>
#include <d3d12.h>

#include <atomic>
#include <cstddef>
#include <format>
#include <mutex>
#include <string>

#include "env_win.h"
#include "larp/core/log.h"
#include "larp/gpu/descriptor_host.h"

namespace larp::gpu::byteviews {
namespace {

static_assert(sizeof(detail::ByteOffsetDesc) == sizeof(D3D12_SHADER_RESOURCE_VIEW_DESC));

constexpr std::string_view kModule = "larp_gpu::byteviews";

// `ID3D12Device15` IID ({76cff76f-1e9b-4450-8cdc-34f1af788e5b}).
constexpr GUID kDevice15 = {0x76cff76f, 0x1e9b, 0x4450, {0x8c, 0xdc, 0x34, 0xf1, 0xaf, 0x78, 0x8e, 0x5b}};
// `D3D12_FEATURE_D3D12_OPTIONS22` (65).
constexpr D3D12_FEATURE kOptions22 = static_cast<D3D12_FEATURE>(65);
// `ID3D12Device14` has 89 COM vtable slots; `ID3D12Device15` adds
// RegisterTrimNotificationCallback (+0), UnregisterTrimNotificationCallback (+1),
// and TryCreateShaderResourceView (+2).
constexpr usize kTryCreateSrvSlot = 89 + 2;

using TryCreateSrvFn = HRESULT(STDMETHODCALLTYPE*)(void* device15, ID3D12Resource* resource,
                                                  const detail::ByteOffsetDesc* desc,
                                                  D3D12_CPU_DESCRIPTOR_HANDLE dest);

struct ByOffset {
  IUnknown* device = nullptr;
  TryCreateSrvFn create = nullptr;
};

std::mutex g_hooks_mu;
ByteviewsHooks g_hooks{};

std::mutex g_init_mu;
bool g_checked = false;
ByOffset g_by_offset{};
std::atomic<bool> g_warned_refused{false};

std::string hresult_text(HRESULT hr) {
  wchar_t wide[256];
  const DWORD n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr,
                                 static_cast<DWORD>(hr), 0, wide, 256, nullptr);
  std::string message;
  for (DWORD i = 0; i < n; ++i) message.push_back(wide[i] < 0x80 ? static_cast<char>(wide[i]) : '?');
  while (!message.empty() && (message.back() == '\r' || message.back() == '\n' || message.back() == ' '))
    message.pop_back();
  const std::string code = std::format("0x{:08X}", static_cast<u32>(hr));
  return message.empty() ? code : std::format("{} ({})", message, code);
}

const ByOffset* by_offset(ID3D12Device* device) {
  const std::lock_guard lock(g_init_mu);
  if (g_checked) return g_by_offset.device != nullptr ? &g_by_offset : nullptr;
  g_checked = true;

  const std::optional<std::string> env_val = env::var(L"LARP_BYTE_VIEWS");
  if (detail::disabled_by_env(env_val)) {
    log_text(Level::Info, kModule,
             "buffer views by byte offset: off (LARP_BYTE_VIEWS=0), every buffer view is made by element");
    return nullptr;
  }
  if (device == nullptr) return nullptr;

  // `D3D12_FEATURE_DATA_D3D12_OPTIONS22`:
  // [0] ShaderExecutionReorderingActuallyReorders, [1] CreateByteOffsetViewsSupported,
  // [2] Max1DDispatchSize, [3] Max1DDispatchMeshSize.
  i32 options[4]{};
  const HRESULT asked = device->CheckFeatureSupport(kOptions22, options, sizeof options);
  const bool supported = SUCCEEDED(asked) && options[1] != 0;

  IUnknown* device15 = nullptr;
  const HRESULT qi = device->QueryInterface(kDevice15, reinterpret_cast<void**>(&device15));
  if (FAILED(qi)) device15 = nullptr;

  log_text(Level::Info, kModule,
           std::format("buffer views by byte offset (ID3D12Device15, D3D12_OPTIONS22): without them a view ending "
                       "past a buffer's first 4 GiB is refused by Microsoft's runtime, which removes the device "
                       "device15={} asked={} supported={}",
                       device15 != nullptr, SUCCEEDED(asked) ? "None" : hresult_text(asked), supported));

  if (device15 == nullptr || !supported) {
    if (device15 != nullptr) device15->Release();
    return nullptr;
  }

  void** const vtable = *reinterpret_cast<void***>(device15);
  g_by_offset.device = device15;
  g_by_offset.create = reinterpret_cast<TryCreateSrvFn>(vtable[kTryCreateSrvSlot]);
  return &g_by_offset;
}

void notify_wrote(usize at, ID3D12Resource* buffer) {
  const ByteviewsHooks h = byteviews_hooks();
  if (h.shows_wrote != nullptr) h.shows_wrote(at, buffer, "as a buffer view");
}

}  // namespace

void set_byteviews_hooks(const ByteviewsHooks& hooks) noexcept {
  const std::lock_guard lock(g_hooks_mu);
  g_hooks = hooks;
}

const ByteviewsHooks& byteviews_hooks() noexcept {
  const std::lock_guard lock(g_hooks_mu);
  static ByteviewsHooks snapshot;
  snapshot = g_hooks;
  return snapshot;
}

void srv(ID3D12Device* device, ID3D12Resource* buffer, const D3D12_SHADER_RESOURCE_VIEW_DESC* desc, u64 element,
         usize at) {
  if (device == nullptr || buffer == nullptr || desc == nullptr) return;
  const D3D12_CPU_DESCRIPTOR_HANDLE handle{at};
  const ByOffset* const ext = element > 0 ? by_offset(device) : nullptr;
  if (ext == nullptr) {
    device->CreateShaderResourceView(buffer, desc, handle);
    notify_wrote(at, buffer);
    return;
  }

  const detail::ByteOffsetDesc by_bytes = detail::to_byte_offset_desc(*desc, element);
  const HRESULT hr = ext->create(ext->device, buffer, &by_bytes, handle);
  if (SUCCEEDED(hr)) {
    notify_wrote(at, buffer);
    return;
  }
  if (!g_warned_refused.exchange(true, std::memory_order_relaxed)) {
    log_text(Level::Warn, kModule,
             std::format("buffer view by byte offset: refused, its slot is left as it was error={} format={} "
                         "offset={:#x} size={:#x} stride={} flags={}",
                         hresult_text(hr), static_cast<u32>(desc->Format), by_bytes.offset, by_bytes.size,
                         by_bytes.stride, by_bytes.flags));
  }
}

void install() {
  descriptor::host::HostHooks h = descriptor::host::host_hooks();
  h.byteviews_srv = &srv;
  descriptor::host::set_host_hooks(h);
}

namespace detail {

ByteOffsetDesc to_byte_offset_desc(const D3D12_SHADER_RESOURCE_VIEW_DESC& desc, u64 element) noexcept {
  return ByteOffsetDesc{
      .format = static_cast<u32>(desc.Format),
      .dimension = kDimensionBufferByteOffset,
      .mapping = desc.Shader4ComponentMapping,
      .offset = desc.Buffer.FirstElement * element,
      .size = u64{desc.Buffer.NumElements} * element,
      .stride = desc.Buffer.StructureByteStride,
      .flags = static_cast<u32>(desc.Buffer.Flags),
  };
}

bool disabled_by_env(std::optional<std::string_view> value) noexcept {
  if (!value) return false;
  std::string_view s = *value;
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) s.remove_suffix(1);
  return s == "0" || s == "off";
}

void reset_for_test() noexcept {
  const std::lock_guard lock(g_init_mu);
  if (g_by_offset.device != nullptr) {
    g_by_offset.device->Release();
    g_by_offset.device = nullptr;
  }
  g_by_offset.create = nullptr;
  g_checked = false;
  g_warned_refused.store(false, std::memory_order_relaxed);
}

}  // namespace detail

}  // namespace larp::gpu::byteviews
