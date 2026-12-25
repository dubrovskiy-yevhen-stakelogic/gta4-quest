// gta4_quest_lean_state, the state shared by the title's Set* hooks (libmain,
// gta4-recomp/src/gta4_native_hooks.cpp) and the renderer plugin
// (rexgpu-gta4-native, quest/lean/lean_state.inc). The one instance and the
// functions below live in rexruntime (lean_state_shared.cpp, built into rexui),
// the only module both of them link.
//
// Mode 0: nothing here is called (the hooks submit every Set* as before).
// Mode 1: the hooks note every Set* here AND submit it (the old path decides);
//         the renderer synthesizes the same Set* bytes for a shadow pipeline
//         state its worker compares with the real one (oracle O2).
// Mode 2: the hooks only note the Set* here (no SubmitTitleCommand, no
//         command_capture_mutex_); before every queued command the renderer
//         emits the noted slots that differ from what its worker last got.
//
// The noted state (slots, dirty/force bits, registrations, the declaration
// intern table) belongs to the thread that issues the D3D Set* calls (the
// "owner", the game render thread) and is not locked: only the owner writes it
// and only the owner's renderer calls read it. A command only the thread that
// holds the guest device issues (draw, clear, resolve, handoff, Present, Set*,
// device created/destroyed, ...) takes the ownership over on the renderer side
// (StateTakeOwnerAccess): the guest serializes device ownership between its
// threads (main / loading-screen presents), so the old owner is not inside a
// Set* hook then. A hook that finds the ownership moved during its note counts
// a note race and notes again (StateShared::note_races, must stay 0).
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include <rex/graphics/gta4_native/title_commands.h>

#define QUEST_LEAN_API __attribute__((visibility("default")))

namespace quest_lean {

namespace gta4 = rex::graphics::gta4_native;

// The Set* commands of every state slot (all uint32 fields, no padding: slots
// compare with memcmp).
struct StateSlots {
  gta4::SetShaderCommand pixel_shader{};
  gta4::SetShaderCommand vertex_shader{};
  gta4::SetVertexDeclarationCommand declaration{};
  std::array<gta4::SetTextureCommand, gta4::kTextureStageCount> textures{};
  std::array<gta4::SetVertexStreamCommand, gta4::kVertexStreamCount> streams{};
  gta4::SetIndexBufferCommand index_buffer{};
  std::array<gta4::SetRenderTargetCommand, gta4::kRenderTargetCount> render_targets{};
  gta4::SetDepthStencilCommand depth_stencil{};
};

// Slot numbers = the renderer's fixed emission order.
enum : uint32_t {
  kSlotPixelShader = 0,
  kSlotVertexShader = 1,
  kSlotDeclaration = 2,
  kSlotTextures = 3,
  kSlotStreams = kSlotTextures + gta4::kTextureStageCount,
  kSlotIndexBuffer = kSlotStreams + gta4::kVertexStreamCount,
  kSlotRenderTargets = kSlotIndexBuffer + 1,
  kSlotDepthStencil = kSlotRenderTargets + gta4::kRenderTargetCount,
  kSlotCount = kSlotDepthStencil + 1,
};
static_assert(kSlotCount <= 64, "one bit per slot");

template <typename T>
std::pair<uint8_t*, size_t> SlotSpan(T& command) {
  static_assert(std::is_trivially_copyable_v<T> && sizeof(T) % sizeof(uint32_t) == 0);
  return {reinterpret_cast<uint8_t*>(&command), sizeof(T)};
}

inline std::pair<uint8_t*, size_t> SlotBytes(StateSlots& slots, uint32_t slot) {
  if (slot == kSlotPixelShader) return SlotSpan(slots.pixel_shader);
  if (slot == kSlotVertexShader) return SlotSpan(slots.vertex_shader);
  if (slot == kSlotDeclaration) return SlotSpan(slots.declaration);
  if (slot < kSlotStreams) return SlotSpan(slots.textures[slot - kSlotTextures]);
  if (slot < kSlotIndexBuffer) return SlotSpan(slots.streams[slot - kSlotStreams]);
  if (slot == kSlotIndexBuffer) return SlotSpan(slots.index_buffer);
  if (slot < kSlotDepthStencil) return SlotSpan(slots.render_targets[slot - kSlotRenderTargets]);
  return SlotSpan(slots.depth_stencil);
}

inline bool IsSetType(gta4::CommandType type) {
  using gta4::CommandType;
  switch (type) {
    case CommandType::kSetPixelShader:
    case CommandType::kSetVertexShader:
    case CommandType::kSetVertexDeclaration:
    case CommandType::kSetTexture:
    case CommandType::kSetDepthStencil:
    case CommandType::kSetRenderTarget:
    case CommandType::kSetVertexStream:
    case CommandType::kSetIndexBuffer:
      return true;
    default:
      return false;
  }
}

// The slot of a Set* command, or -1 when it is not one or when the renderer
// would reject it (the size / device / range checks of CoalesceStateCommand and
// ValidateAndCopyCommand for these types).
inline int SlotOf(const void* command, size_t size) {
  using gta4::CommandType;
  if (!command || size < sizeof(gta4::CommandHeader)) return -1;
  gta4::CommandHeader header;
  std::memcpy(&header, command, sizeof(header));
  const auto valid = [&](size_t expected, uint32_t device) {
    return size == expected && header.size == expected && device != 0;
  };
  switch (header.type) {
    case CommandType::kSetPixelShader:
    case CommandType::kSetVertexShader: {
      if (size != sizeof(gta4::SetShaderCommand)) return -1;
      gta4::SetShaderCommand shader;
      std::memcpy(&shader, command, sizeof(shader));
      if (!valid(sizeof(shader), shader.device)) return -1;
      return header.type == CommandType::kSetPixelShader ? kSlotPixelShader : kSlotVertexShader;
    }
    case CommandType::kSetVertexDeclaration: {
      if (size != sizeof(gta4::SetVertexDeclarationCommand)) return -1;
      gta4::SetVertexDeclarationCommand declaration;
      std::memcpy(&declaration, command, sizeof(declaration));
      return valid(sizeof(declaration), declaration.device) ? int(kSlotDeclaration) : -1;
    }
    case CommandType::kSetTexture: {
      if (size != sizeof(gta4::SetTextureCommand)) return -1;
      gta4::SetTextureCommand texture;
      std::memcpy(&texture, command, sizeof(texture));
      if (!valid(sizeof(texture), texture.device) || texture.stage >= gta4::kTextureStageCount ||
          texture.vector_font_id > 3) {
        return -1;
      }
      return int(kSlotTextures + texture.stage);
    }
    case CommandType::kSetVertexStream: {
      if (size != sizeof(gta4::SetVertexStreamCommand)) return -1;
      gta4::SetVertexStreamCommand stream;
      std::memcpy(&stream, command, sizeof(stream));
      if (!valid(sizeof(stream), stream.device) || stream.stream >= gta4::kVertexStreamCount)
        return -1;
      return int(kSlotStreams + stream.stream);
    }
    case CommandType::kSetIndexBuffer: {
      if (size != sizeof(gta4::SetIndexBufferCommand)) return -1;
      gta4::SetIndexBufferCommand index;
      std::memcpy(&index, command, sizeof(index));
      return valid(sizeof(index), index.device) ? int(kSlotIndexBuffer) : -1;
    }
    case CommandType::kSetRenderTarget: {
      if (size != sizeof(gta4::SetRenderTargetCommand)) return -1;
      gta4::SetRenderTargetCommand target;
      std::memcpy(&target, command, sizeof(target));
      if (!valid(sizeof(target), target.device) || target.index >= gta4::kRenderTargetCount)
        return -1;
      return int(kSlotRenderTargets + target.index);
    }
    case CommandType::kSetDepthStencil: {
      if (size != sizeof(gta4::SetDepthStencilCommand)) return -1;
      gta4::SetDepthStencilCommand depth;
      std::memcpy(&depth, command, sizeof(depth));
      return valid(sizeof(depth), depth.device) ? int(kSlotDepthStencil) : -1;
    }
    default:
      return -1;
  }
}

// ValidateAndCopyCommand's checks of a RegisterVertexDeclarationCommand.
inline bool ValidDeclaration(const gta4::RegisterVertexDeclarationCommand& declaration) {
  if (declaration.header.size != sizeof(gta4::RegisterVertexDeclarationCommand) ||
      declaration.header.type != gta4::CommandType::kRegisterVertexDeclaration ||
      !declaration.device || !declaration.declaration || !declaration.element_count ||
      declaration.element_count > gta4::kMaximumVertexElementCount ||
      declaration.maximum_stream >= gta4::kVertexStreamCount) {
    return false;
  }
  for (uint32_t index = 0; index < declaration.element_count; ++index) {
    const gta4::VertexElement& element = declaration.elements[index];
    if (element.stream >= gta4::kVertexStreamCount || element.stream > declaration.maximum_stream ||
        element.usage > 13) {
      return false;
    }
  }
  return true;
}

// What RegisterVertexDeclaration keeps of a registration: maximum stream and
// elements (the count is the size).
struct DeclarationContent {
  uint32_t maximum_stream = 0;
  std::vector<gta4::VertexElement> elements;
  bool Equals(const gta4::RegisterVertexDeclarationCommand& declaration) const {
    return maximum_stream == declaration.maximum_stream &&
           elements.size() == declaration.element_count &&
           std::memcmp(elements.data(), declaration.elements,
                       elements.size() * sizeof(gta4::VertexElement)) == 0;
  }
  void Assign(const gta4::RegisterVertexDeclarationCommand& declaration) {
    maximum_stream = declaration.maximum_stream;
    elements.assign(declaration.elements, declaration.elements + declaration.element_count);
  }
};

// Why a Set* reached SubmitNativeCommand from a hook while the renderer's mode
// was 1/2 (StateShared::hook_counts, counted by the hooks): forced to 0 by a
// cached list being built (its Set* are captured), a fire/TV/phone trace
// switch, the phase statistics, a gpu-pass envelope; or a pass-through the
// hooks always make: the vector-font SetTexture, a cached-list replay's Set*.
enum HookCount : uint32_t {
  kHookForcedCapture,
  kHookForcedTraces,
  kHookForcedPhaseStats,
  kHookForcedGpuPass,
  kHookFont,
  kHookReplay,
  kHookCountCount,
};
// StateShared::hook_armed bits (the hooks' g_native_trace_armed reasons,
// stored at every Present): the renderer forces mode 0 while any is set, so
// both sides agree.
enum : uint32_t {
  kHookArmedTraces = 1,
  kHookArmedPhaseStats = 2,
  kHookArmedGpuPass = 4,
};

// A counter with one writer (the owner), read by the renderer's Present.
struct OwnerCounter {
  std::atomic<uint64_t> value{0};
  void Add(uint64_t n = 1) {
    value.store(value.load(std::memory_order_relaxed) + n, std::memory_order_relaxed);
  }
  uint64_t Get() const { return value.load(std::memory_order_relaxed); }
};

struct StateShared {
  // --- Owner thread only (hooks; the renderer's syncs on the owner thread).
  StateSlots slots{};  // the last command noted per slot
  uint64_t dirty = 0;  // slots noted since the last sync
  uint64_t force = 0;  // ... of which emit even when equal to what the worker got
  // Mode 2: registrations with new content, emitted ahead of the slots.
  std::vector<gta4::RegisterVertexDeclarationCommand> registrations;
  // Declaration content per handle, as the renderer's worker last registered
  // it; valid while declarations_epoch == declarations_epoch_global.
  std::unordered_map<uint32_t, DeclarationContent> declarations;
  uint64_t declarations_epoch = 0;
  OwnerCounter notes, declaration_hits, declaration_new, declaration_invalid;

  // --- Any thread.
  std::atomic<uint32_t> hook_mode{0};   // latched by the renderer at a Present
  std::atomic<uint32_t> hook_armed{0};  // kHookArmed* (hooks, every Present)
  std::array<std::atomic<uint64_t>, kHookCountCount> hook_counts{};  // HookCount
  std::atomic<uint64_t> owner_changes{0};  // hook side: a new thread took the ownership
  std::atomic<uint64_t> note_races{0};     // a note overlapped a renderer takeover
  // Bumped when the worker's declaration table no longer matches the intern
  // table (device destroyed, mode change, a registration from another thread).
  std::atomic<uint64_t> declarations_epoch_global{1};
};

// Bound of the intern table (cleared beyond it: everything re-registers once).
inline constexpr size_t kMaxDeclarations = 16384;

// The one instance.
QUEST_LEAN_API StateShared& State();

// Renderer side, under its command_capture_mutex_ (so one caller at a time):
// true when the calling thread owns the noted state (the thread of the last
// note or takeover; with allow_unowned also when nobody noted anything yet),
// and then the state may be read and written until StateEndOwnerAccess(). A
// hook taking the ownership on another thread (rare: the D3D thread changed)
// waits for that end (Dekker-style flags, seq_cst), so the old owner's sync
// never races the new owner's notes. False: nothing to release.
QUEST_LEAN_API bool StateBeginOwnerAccess(bool allow_unowned);
// Renderer side, same lock, for a command only the device-holding thread
// issues: the calling thread becomes the owner and holds the access (always;
// release with StateEndOwnerAccess). True when the ownership moved from
// another thread (the renderer counts it as a takeover).
QUEST_LEAN_API bool StateTakeOwnerAccess();
QUEST_LEAN_API void StateEndOwnerAccess();

// Mode 1: the command the calling thread's hook noted and is now submitting
// itself (nullptr if none); clears it. The renderer calls it once per command;
// the hook calls it again after its submission, so nothing lingers.
QUEST_LEAN_API const void* StateTakeNoted();

// gta4_quest_r112 bit 128 / its check: the hooks' thread identity and the noted-command read without
// dynamic TLS. Called by the renderer on the owner thread outside its hooks (the title latch at a
// captured Present): the stored owner is translated to the new form. Totals of the check (identity /
// noted answers compared with the TLS ones, and the differences: must be 0).
QUEST_LEAN_API void StateSetTlsFree(bool on, bool check);
QUEST_LEAN_API void StateTlsTotals(uint64_t* checked, uint64_t* bad);

// The renderer's latched mode for the Set* hooks (0, 1, 2).
QUEST_LEAN_API uint32_t StateHookMode();

// A Set* command (SetShader PS/VS, SetVertexDeclaration, SetTexture,
// SetDepthStencil, SetRenderTarget, SetVertexStream, SetIndexBuffer) exactly as
// the hook built it, after its guest effects. force: emit it even when it
// equals what the worker last got (a vertex declaration whose content was just
// interned as new). Invalid commands (rejected by the renderer) are ignored.
// mode: the hook's own mode (1/2); 1 also marks the command as the hook's own
// submission (the hook submits it right after).
QUEST_LEAN_API void StateNoteSet(const void* command, size_t size, bool force, uint32_t mode);

// The RegisterVertexDeclarationCommand a SetVertexDeclaration hook built. Call
// it BEFORE noting the SetVertexDeclaration (and in mode 1 before submitting
// the registration). Interns the content per handle: true when it is new for
// the handle (the Set must then be noted with force), and then queues the
// registration for the next sync (mode 2: it replaces the queued
// RegisterVertexDeclaration command; mode 1: it feeds the shadow declaration
// table of oracle O2). Mode 1 also marks it as the hook's own submission.
QUEST_LEAN_API bool StateNoteDeclaration(const void* register_command, size_t size, uint32_t mode);

// A hook count (HookCount), any thread.
inline void CountHook(uint32_t which) {
  State().hook_counts[which].fetch_add(1, std::memory_order_relaxed);
}

// Owner thread: drops the intern table when its epoch is stale or it is full.
inline void RefreshDeclarations(StateShared& state) {
  const uint64_t epoch = state.declarations_epoch_global.load(std::memory_order_acquire);
  if (state.declarations_epoch != epoch || state.declarations.size() > kMaxDeclarations) {
    state.declarations.clear();
    state.declarations_epoch = epoch;
  }
}

}  // namespace quest_lean
