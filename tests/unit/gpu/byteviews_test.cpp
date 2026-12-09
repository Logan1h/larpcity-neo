// byteviews.rs: buffer shader resource views by byte offset, descriptor conversion,
// env opt-out, host hook wiring, and live D3D12 device smoke check.
#include <windows.h>
#include <d3d12.h>

#include <optional>
#include <string_view>

#include "check.h"
#include "larp/gpu/byteviews.h"
#include "larp/gpu/descriptor_host.h"

#define CK(...) CHECK((__VA_ARGS__))

namespace bv = larp::gpu::byteviews;
namespace dh = larp::gpu::descriptor::host;

namespace {

int g_wrote_calls = 0;
ID3D12Resource* g_last_resource = nullptr;
larp::usize g_last_at = 0;

ID3D12Device* create_test_device() {
  const HMODULE module = LoadLibraryExW(L"d3d12.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (module == nullptr) return nullptr;
  using Create = HRESULT(WINAPI*)(IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**);
  const auto create = reinterpret_cast<Create>(reinterpret_cast<void*>(GetProcAddress(module, "D3D12CreateDevice")));
  if (create == nullptr) return nullptr;
  ID3D12Device* dev = nullptr;
  if (FAILED(create(nullptr, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), reinterpret_cast<void**>(&dev))))
    return nullptr;
  return dev;
}

}  // namespace

TEST(gpu_byteviews_desc_conversion_and_64bit_offset) {
  D3D12_SHADER_RESOURCE_VIEW_DESC desc{};
  desc.Format = DXGI_FORMAT_R32_TYPELESS;
  desc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
  desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
  desc.Buffer.FirstElement = 0x4000'0010ULL;  // > 4 GiB when multiplied by 4
  desc.Buffer.NumElements = 256;
  desc.Buffer.StructureByteStride = 0;
  desc.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;

  const bv::detail::ByteOffsetDesc out = bv::detail::to_byte_offset_desc(desc, 4);
  CK(out.format == static_cast<larp::u32>(DXGI_FORMAT_R32_TYPELESS));
  CK(out.dimension == bv::detail::kDimensionBufferByteOffset);
  CK(out.mapping == D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING);
  CK(out.offset == 0x1'0000'0040ULL);
  CK(out.size == 1024ULL);
  CK(out.stride == 0);
  CK(out.flags == static_cast<larp::u32>(D3D12_BUFFER_SRV_FLAG_RAW));

  CK(!bv::detail::disabled_by_env(std::nullopt));
  CK(!bv::detail::disabled_by_env("1"));
  CK(bv::detail::disabled_by_env("0"));
  CK(bv::detail::disabled_by_env("off"));
  CK(bv::detail::disabled_by_env(" off "));
}

TEST(gpu_byteviews_install_wires_host_hook) {
  const dh::HostHooks saved = dh::host_hooks();
  bv::install();
  CK(dh::host_hooks().byteviews_srv == &bv::srv);
  dh::set_host_hooks(saved);
}

TEST(gpu_byteviews_srv_fallback_and_device_smoke) {
  bv::detail::reset_for_test();
  const bv::ByteviewsHooks saved_bv = bv::byteviews_hooks();
  g_wrote_calls = 0;
  g_last_resource = nullptr;
  g_last_at = 0;
  bv::set_byteviews_hooks(bv::ByteviewsHooks{
      .shows_wrote =
          [](larp::usize at, ID3D12Resource* resource, const char*) {
            ++g_wrote_calls;
            g_last_at = at;
            g_last_resource = resource;
          },
  });

  ID3D12Device* const dev = create_test_device();
  if (dev != nullptr) {
    D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
    heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    heap_desc.NumDescriptors = 4;
    ID3D12DescriptorHeap* heap = nullptr;
    if (SUCCEEDED(dev->CreateDescriptorHeap(&heap_desc, __uuidof(ID3D12DescriptorHeap),
                                            reinterpret_cast<void**>(&heap)))) {
      D3D12_HEAP_PROPERTIES hp{};
      hp.Type = D3D12_HEAP_TYPE_DEFAULT;
      D3D12_RESOURCE_DESC rd{};
      rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
      rd.Width = 4096;
      rd.Height = 1;
      rd.DepthOrArraySize = 1;
      rd.MipLevels = 1;
      rd.SampleDesc.Count = 1;
      rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
      ID3D12Resource* buf = nullptr;
      if (SUCCEEDED(dev->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, D3D12_RESOURCE_STATE_COMMON,
                                                nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&buf)))) {
        const larp::usize slot = static_cast<larp::usize>(heap->GetCPUDescriptorHandleForHeapStart().ptr);
        D3D12_SHADER_RESOURCE_VIEW_DESC srv_desc{};
        srv_desc.Format = DXGI_FORMAT_R32_TYPELESS;
        srv_desc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
        srv_desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        srv_desc.Buffer.NumElements = 64;
        srv_desc.Buffer.Flags = D3D12_BUFFER_SRV_FLAG_RAW;

        // Element == 0 forces element-based CreateShaderResourceView fallback.
        bv::srv(dev, buf, &srv_desc, 0, slot);
        CK(g_wrote_calls == 1);
        CK(g_last_at == slot);
        CK(g_last_resource == buf);

        // Element == 4 uses TryCreateShaderResourceView when supported or falls back cleanly.
        bv::srv(dev, buf, &srv_desc, 4, slot);
        CK(g_wrote_calls == 2);
        buf->Release();
      }
      heap->Release();
    }
    dev->Release();
  }

  bv::set_byteviews_hooks(saved_bv);
  bv::detail::reset_for_test();
}
