#include "larp/gpu/formatviews.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <format>
#include <utility>

#include "larp/core/log.h"
#include "larp/gpu/descriptor_host.h"
#include "larp/gpu/formats.h"
#include "larp/gpu/resource.h"

namespace larp::gpu::formatviews {
namespace {

constexpr std::string_view kModule = "larp_gpu::formatviews";

// The pairs (format written, format read through a placed view): the title
// states one (R32_UINT = 42 written, R9G9B9E5_SHAREDEXP = 67 read).
constexpr std::array<std::pair<u32, u32>, 1> kCasts = {{{42, 67}}};

constexpr usize kCounts = 12;

struct alignas(64) AlignedCounter {
  std::atomic<u64> value{0};
};

FormatviewsHooks g_hooks{};
std::atomic<bool> g_said{false};
std::array<AlignedCounter, kCounts> g_counts{};

[[nodiscard]] N to_n(resource::CastCount c) noexcept {
  switch (c) {
    case resource::CastCount::Made:
      return N::Made;
    case resource::CastCount::Alive:
      return N::Alive;
    case resource::CastCount::AliveBytes:
      return N::AliveBytes;
    case resource::CastCount::AliveViewed:
      return N::AliveViewed;
    case resource::CastCount::NoCap:
      return N::NoCap;
    case resource::CastCount::Failed:
      return N::Failed;
    case resource::CastCount::TitleLists:
      return N::TitleLists;
  }
  return N::TitleLists;
}

[[nodiscard]] N to_n(descriptor::host::FormatCount c) noexcept {
  switch (c) {
    case descriptor::host::FormatCount::OtherFamily:
      return N::OtherFamily;
    case descriptor::host::FormatCount::Views:
      return N::Views;
    case descriptor::host::FormatCount::LeftShape:
      return N::LeftShape;
    case descriptor::host::FormatCount::LeftNotCastable:
      return N::LeftNotCastable;
  }
  return N::OtherFamily;
}

}  // namespace

void set_formatviews_hooks(const FormatviewsHooks& hooks) noexcept { g_hooks = hooks; }

const FormatviewsHooks& formatviews_hooks() noexcept { return g_hooks; }

ID3D12Device10* casting() {
  if (g_hooks.host_format_casting == nullptr) return nullptr;
  const auto info = g_hooks.host_format_casting();
  if (!info.has_value()) return nullptr;
  if (!g_said.exchange(true, std::memory_order_relaxed)) {
    log_text(Level::Info, kModule,
             std::format("format views: relaxed_format_casting={} device10={}: a texture shaders write in a format "
                         "the pair table casts is made castable to the format it is read in, and the views placed at "
                         "its memory in that format are views of it (without the host's answer: copied into a texture "
                         "of their own)",
                         info->relaxed, info->device10));
  }
  return info->device;
}

bool pair(u32 written, u32 read) noexcept {
  for (const auto& [w, r] : kCasts) {
    if (w == written && r == read) return true;
  }
  return false;
}

std::vector<u32> casts_for(u32 format, u32 flags, u32 samples, std::span<const u32> title) {
  constexpr u32 kDepth = 0x2;
  constexpr u32 kUnordered = 0x4;
  std::vector<u32> casts;
  if ((flags & kUnordered) != 0 && (flags & kDepth) == 0 && samples <= 1) {
    for (const auto& [w, r] : kCasts) {
      if (w == format) casts.push_back(r);
    }
  }
  for (const u32 raw : title) {
    const u32 f = formats::pc_format(raw);
    if (f != 0 && f != format && std::ranges::find(casts, f) == casts.end()) {
      casts.push_back(f);
    }
  }
  return casts;
}

void add(N n, u64 by) noexcept {
  const auto idx = static_cast<usize>(n);
  if (idx < kCounts) g_counts[idx].value.fetch_add(by, std::memory_order_relaxed);
}

void sub(N n, u64 by) noexcept {
  const auto idx = static_cast<usize>(n);
  if (idx < kCounts) g_counts[idx].value.fetch_sub(by, std::memory_order_relaxed);
}

u64 count(N n) noexcept {
  const auto idx = static_cast<usize>(n);
  return idx < kCounts ? g_counts[idx].value.load(std::memory_order_relaxed) : 0;
}

void install() {
  resource::ResourceHooks rh = resource::resource_hooks();
  rh.formatviews_pair = &pair;
  rh.formatviews_casts_for = &casts_for;
  rh.formatviews_casting = []() -> bool { return casting() != nullptr; };
  rh.formatviews_add = [](resource::CastCount n, u64 by) { add(to_n(n), by); };
  rh.formatviews_sub = [](resource::CastCount n, u64 by) { sub(to_n(n), by); };
  resource::set_resource_hooks(rh);

  descriptor::host::HostHooks dh = descriptor::host::host_hooks();
  dh.formatviews_add = [](descriptor::host::FormatCount n, u64 by) { add(to_n(n), by); };
  descriptor::host::set_host_hooks(dh);
}

namespace detail {

void reset_for_test() noexcept {
  g_hooks = {};
  g_said.store(false, std::memory_order_relaxed);
  for (auto& c : g_counts) {
    c.value.store(0, std::memory_order_relaxed);
  }
}

}  // namespace detail

}  // namespace larp::gpu::formatviews
