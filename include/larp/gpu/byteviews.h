// Buffer shader resource views by byte offset (port of larp-gpu byteviews.rs
// at 06c7b857).
//
// `ID3D12Device::CreateShaderResourceView` places a buffer view by element
// and, on Microsoft's runtime, refuses views ending past the buffer's first
// 4 GiB (removing the device with DXGI_ERROR_INVALID_CALL).
// `ID3D12Device15::TryCreateShaderResourceView` with
// `D3D12_SRV_DIMENSION_BUFFER_BYTE_OFFSET` (12) places the view by a 64-bit
// byte offset and size when the Agility SDK runtime and driver report
// `D3D12_OPTIONS22.CreateByteOffsetViewsSupported`.
//
// `LARP_BYTE_VIEWS=0` or `off` disables byte-offset views and falls back to
// element-based `CreateShaderResourceView`.
#pragma once

#include <optional>
#include <string_view>

#include "larp/core/base.h"

struct ID3D12Device;
struct ID3D12Resource;
struct D3D12_SHADER_RESOURCE_VIEW_DESC;

namespace larp::gpu::byteviews {

struct ByteviewsHooks {
  // shows::wrote(at, resource, what) (null: no-op).
  void (*shows_wrote)(usize at, ID3D12Resource* resource, const char* what) = nullptr;
};

void set_byteviews_hooks(const ByteviewsHooks& hooks) noexcept;
[[nodiscard]] const ByteviewsHooks& byteviews_hooks() noexcept;

// Places the buffer SRV `desc` (dimension BUFFER) of `buffer` into the host
// CPU descriptor slot `at`: by byte offset where the device supports it and
// `element > 0`, else by element.
void srv(ID3D12Device* device, ID3D12Resource* buffer, const D3D12_SHADER_RESOURCE_VIEW_DESC* desc, u64 element,
         usize at);

// Wires `descriptor::host::HostHooks::byteviews_srv` to `&srv`, preserving the
// other entries of `descriptor::host::host_hooks()`.
void install();

namespace detail {

inline constexpr u32 kDimensionBufferByteOffset = 12;

// Layout-compatible `D3D12_SHADER_RESOURCE_VIEW_DESC` with
// `D3D12_BUFFER_SRV_BYTE_OFFSET` (format, dimension, mapping, offset, size,
// stride, flags).
struct ByteOffsetDesc {
  u32 format = 0;
  u32 dimension = 0;
  u32 mapping = 0;
  u64 offset = 0;
  u64 size = 0;
  u32 stride = 0;
  u32 flags = 0;
};

[[nodiscard]] ByteOffsetDesc to_byte_offset_desc(const D3D12_SHADER_RESOURCE_VIEW_DESC& desc, u64 element) noexcept;
[[nodiscard]] bool disabled_by_env(std::optional<std::string_view> value) noexcept;
void reset_for_test() noexcept;

}  // namespace detail

}  // namespace larp::gpu::byteviews
