// Views of a texture in another format (port of larp-gpu formatviews.rs at 06c7b857).
//
// The title packs light as R9G9B9E5 into R32_UINT textures with compute shaders
// and reads them through shader views it places at the textures' addresses in
// R9G9B9E5. Such a texture's host copy is made castable to the other format
// (`resource`), and the placed view is made a view of it (`resource::cast_at`,
// `descriptor::host::placed_texture`): the view names the texture the shaders
// write, whose state the title's own barriers set. Without the host's answer
// the view has a texture of its own, copied into from the written one.
#pragma once

#include <optional>
#include <span>
#include <vector>

#include "larp/core/base.h"
#include "larp/gpu/host_device.h"

struct ID3D12Device10;

namespace larp::gpu::formatviews {

struct FormatviewsHooks {
  // Host::format_casting() (null or nullopt: no host / no answer).
  std::optional<host::Casting> (*host_format_casting)() = nullptr;
};

void set_formatviews_hooks(const FormatviewsHooks& hooks) noexcept;
[[nodiscard]] const FormatviewsHooks& formatviews_hooks() noexcept;

// Counts: since the start unless said.
enum class N : u8 {
  // Host textures made castable.
  Made,
  // Of them alive, their bytes, and those alive with a cast view made.
  Alive,
  AliveBytes,
  AliveViewed,
  // Host textures that would have been castable, made as before: the host has
  // no answer; its creation failed.
  NoCap,
  Failed,
  // Slots of cast views made: views of the written texture.
  Views,
  // Slots of views of a pair at a texture the host writes left to the copy:
  // shapes the rule does not take, the texture's host copy not castable.
  LeftShape,
  LeftNotCastable,
  // Per frame: the copies `texture::alias` recorded.
  Copies,
  // Views refused as of another family (`descriptor::host` `fits`).
  OtherFamily,
  // The title's committed resources (device 0x3f8) with a castable list.
  TitleLists,
};

// The host device to make castable textures with: if the host has
// `ID3D12Device10` and reports relaxed format casting. Asked once
// (`host_format_casting`), and said. Returns a borrowed pointer (never Release).
[[nodiscard]] ID3D12Device10* casting();

// Whether the pair table casts textures written as `written` to `read`.
[[nodiscard]] bool pair(u32 written, u32 read) noexcept;

// The formats outside its family a host texture of `format` (the host's),
// with resource `flags` and `samples`, is made castable to: those the pair
// table pairs with its format, for a texture shaders write (unordered
// access) that is no depth texture and has one sample; and the title's own
// castable list `title` (`resource::create_committed3`), in the host's formats.
[[nodiscard]] std::vector<u32> casts_for(u32 format, u32 flags, u32 samples, std::span<const u32> title);

void add(N n, u64 by) noexcept;
void sub(N n, u64 by) noexcept;
[[nodiscard]] u64 count(N n) noexcept;

// Wires `resource::ResourceHooks::formatviews_*` and
// `descriptor::host::HostHooks::formatviews_add`, preserving all other entries.
void install();

namespace detail {

void reset_for_test() noexcept;

}  // namespace detail

}  // namespace larp::gpu::formatviews
