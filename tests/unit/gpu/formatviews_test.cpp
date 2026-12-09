#include "larp/gpu/formatviews.h"

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

#include "check.h"
#include "larp/gpu/descriptor_host.h"
#include "larp/gpu/formats.h"
#include "larp/gpu/resource.h"

using namespace larp;
namespace fv = larp::gpu::formatviews;
namespace rs = larp::gpu::resource;
namespace dh = larp::gpu::descriptor::host;

namespace {

std::optional<larp::gpu::host::Casting> g_casting_reply;

}  // namespace

TEST(gpu_formatviews_pair) {
  CHECK(fv::pair(42, 67));
  CHECK(!fv::pair(67, 42));
  CHECK(!fv::pair(42, 42));
  CHECK(!fv::pair(0, 67));
}

TEST(gpu_formatviews_casts_for) {
  constexpr u32 kDepth = 0x2;
  constexpr u32 kUnordered = 0x4;

  // R32_UINT (42) with UNORDERED and single sample gets R9G9B9E5_SHAREDEXP (67).
  const auto c1 = fv::casts_for(42, kUnordered, 1, {});
  CHECK(c1 == std::vector<u32>{67});

  const auto c0 = fv::casts_for(42, kUnordered, 0, {});
  CHECK(c0 == std::vector<u32>{67});

  // Missing UNORDERED, DEPTH set, or MSAA (> 1 sample) omits the pair table entry.
  CHECK(fv::casts_for(42, 0, 1, {}).empty());
  CHECK(fv::casts_for(42, kUnordered | kDepth, 1, {}).empty());
  CHECK(fv::casts_for(42, kUnordered, 2, {}).empty());

  // Title list entries are translated through pc_format, filtering 0, self-format, and duplicates.
  const std::array<u32, 5> title = {
      0,                          // unknown -> 0, skipped
      42,                         // maps to pc_format(42) if non-zero (same or different)
      67,                         // already present from pair table when 67 maps to 67
      28,                         // DXGI_FORMAT_R8G8B8A8_UNORM
      28,                         // duplicate
  };
  const auto c2 = fv::casts_for(42, kUnordered, 1, title);
  const u32 p42 = larp::gpu::formats::pc_format(42);
  const u32 p67 = larp::gpu::formats::pc_format(67);
  const u32 p28 = larp::gpu::formats::pc_format(28);
  std::vector<u32> expected = {67};
  for (const u32 p : {p42, p67, p28}) {
    if (p != 0 && p != 42 && std::ranges::find(expected, p) == expected.end()) {
      expected.push_back(p);
    }
  }
  CHECK(c2 == expected);
}

TEST(gpu_formatviews_casting_hook) {
  fv::detail::reset_for_test();

  // Null hook -> nullptr.
  CHECK(fv::casting() == nullptr);

  // Hook returning nullopt -> nullptr.
  g_casting_reply = std::nullopt;
  fv::set_formatviews_hooks({.host_format_casting = [] { return g_casting_reply; }});
  CHECK(fv::casting() == nullptr);

  // Hook returning a borrowed ID3D12Device10* (dummy pointer, never dereferenced).
  auto* const dummy = reinterpret_cast<ID3D12Device10*>(std::uintptr_t{0x12340});
  g_casting_reply = larp::gpu::host::Casting{dummy, true, true};
  CHECK(fv::casting() == dummy);
  // Second call keeps returning the pointer.
  CHECK(fv::casting() == dummy);

  fv::detail::reset_for_test();
}

TEST(gpu_formatviews_counters) {
  fv::detail::reset_for_test();

  fv::add(fv::N::Made, 3);
  fv::add(fv::N::Alive, 5);
  fv::sub(fv::N::Alive, 2);
  fv::add(fv::N::AliveBytes, 4096);
  fv::add(fv::N::TitleLists, 7);

  CHECK(fv::count(fv::N::Made) == 3);
  CHECK(fv::count(fv::N::Alive) == 3);
  CHECK(fv::count(fv::N::AliveBytes) == 4096);
  CHECK(fv::count(fv::N::TitleLists) == 7);
  CHECK(fv::count(fv::N::NoCap) == 0);

  fv::detail::reset_for_test();
  CHECK(fv::count(fv::N::Made) == 0);
}

TEST(gpu_formatviews_install_wires_hooks) {
  fv::detail::reset_for_test();
  const rs::ResourceHooks saved_rh = rs::resource_hooks();
  const dh::HostHooks saved_dh = dh::host_hooks();

  // Pre-populate sentinel entries and ensure install() preserves them.
  ID3D12Device* (*const sentinel_dev)() = []() -> ID3D12Device* { return nullptr; };
  ID3D12Device* (*const sentinel_dh_dev)() = []() -> ID3D12Device* { return nullptr; };

  rs::ResourceHooks pre_rh = saved_rh;
  pre_rh.host_device = sentinel_dev;
  rs::set_resource_hooks(pre_rh);

  dh::HostHooks pre_dh = saved_dh;
  pre_dh.device = sentinel_dh_dev;
  dh::set_host_hooks(pre_dh);

  g_casting_reply = larp::gpu::host::Casting{reinterpret_cast<ID3D12Device10*>(std::uintptr_t{0x56780}), true, true};
  fv::set_formatviews_hooks({.host_format_casting = [] { return g_casting_reply; }});

  fv::install();

  const rs::ResourceHooks& rh = rs::resource_hooks();
  const dh::HostHooks& dhooks = dh::host_hooks();

  CHECK(rh.host_device == sentinel_dev);
  CHECK(dhooks.device == sentinel_dh_dev);
  CHECK(rh.formatviews_pair != nullptr && rh.formatviews_pair(42, 67));
  CHECK(rh.formatviews_casts_for != nullptr && rh.formatviews_casts_for(42, 0x4, 1, {}) == std::vector<u32>{67});
  CHECK(rh.formatviews_casting != nullptr && rh.formatviews_casting());

  rh.formatviews_add(rs::CastCount::Alive, 4);
  rh.formatviews_sub(rs::CastCount::Alive, 1);
  rh.formatviews_add(rs::CastCount::TitleLists, 2);
  dhooks.formatviews_add(dh::FormatCount::OtherFamily, 9);
  dhooks.formatviews_add(dh::FormatCount::Views, 6);

  CHECK(fv::count(fv::N::Alive) == 3);
  CHECK(fv::count(fv::N::TitleLists) == 2);
  CHECK(fv::count(fv::N::OtherFamily) == 9);
  CHECK(fv::count(fv::N::Views) == 6);

  rs::set_resource_hooks(saved_rh);
  dh::set_host_hooks(saved_dh);
  fv::detail::reset_for_test();
}
