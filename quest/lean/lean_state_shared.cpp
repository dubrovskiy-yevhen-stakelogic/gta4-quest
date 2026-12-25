// gta4_quest_lean_state: the state shared by the Set* hooks and the renderer
// plugin (quest/lean/lean_state_shared.h). Built into rexui (rexruntime), which
// both libmain and rexgpu-gta4-native link.

#include "lean_state_shared.h"

#include <thread>

namespace quest_lean {

namespace {

StateShared g_state;
// Its address identifies the calling thread.
thread_local uint8_t t_token = 0;
std::atomic<const void*> g_owner{nullptr};
// The renderer is between StateBeginOwnerAccess / StateTakeOwnerAccess and
// StateEndOwnerAccess.
std::atomic<bool> g_access{false};
// Mode 1: the command a hook noted and is submitting itself.
thread_local const void* t_noted = nullptr;

// gta4_quest_r112 bit 128: the thread identity without a dynamic-TLS access (this library is dlopen'ed:
// every t_token / t_noted access is a TLSDESC resolver call). The renderer switches the form on the
// owner thread outside its hooks (StateSetTlsFree), translating the stored owner from the old form of
// the caller to the new one, so the switch is not seen as an ownership move. Identity = the thread
// pointer (aarch64 TPIDR_EL0: unique among live threads, never null); elsewhere the TLS address stays
// the identity.
std::atomic<bool> g_tls_free{false};
std::atomic<bool> g_tls_check{false};
// Check bit 128: the owner kept in the TLS form as well; every owner test is compared.
std::atomic<const void*> g_owner_shadow{nullptr};
std::atomic<uint64_t> g_tl_checked{0}, g_tl_bad{0};
// t_noted values that are non-null, over all threads (each thread counts its own): 0 = no thread has a
// noted command, so StateTakeNoted needs no TLS read.
std::atomic<uint32_t> g_noted_outstanding{0};
const void* const kOtherOwner = reinterpret_cast<const void*>(uintptr_t(1));  // shadow: another thread

inline const void* ThreadPointerToken() {
#if defined(__aarch64__)
  return __builtin_thread_pointer();
#else
  return &t_token;
#endif
}
inline const void* Self() {
  return g_tls_free.load(std::memory_order_relaxed) ? ThreadPointerToken() : &t_token;
}
inline bool Checking() {
  return g_tls_free.load(std::memory_order_relaxed) && g_tls_check.load(std::memory_order_relaxed);
}
// `owner` (a loaded g_owner) is the calling thread: the TLS-free answer, compared under check with the
// shadow's TLS-form answer. On a difference "not the owner" is used (the shadow is stored after g_owner,
// not with it, so two threads taking ownership at once can leave it naming the other one; "not the owner"
// is the side every caller handles safely -- a fresh TakeOwnership, a skipped access, or a take seen as a
// move).
inline bool IsSelf(const void* owner) {
  const bool fast = owner == Self();
  if (Checking()) [[unlikely]] {
    const bool tls = g_owner_shadow.load(std::memory_order_seq_cst) == &t_token;
    g_tl_checked.fetch_add(1, std::memory_order_relaxed);
    if (tls != fast) g_tl_bad.fetch_add(1, std::memory_order_relaxed);
    return tls && fast;
  }
  return fast;
}
inline void ShadowOwnerSelf() {
  if (Checking()) [[unlikely]] g_owner_shadow.store(&t_token, std::memory_order_seq_cst);
}
inline void SetNoted(const void* command) {
  if (command && !t_noted) g_noted_outstanding.fetch_add(1, std::memory_order_relaxed);
  else if (!command && t_noted) g_noted_outstanding.fetch_sub(1, std::memory_order_relaxed);
  t_noted = command;
}

// Hook side, before touching the owner-thread state. On the owner thread one
// relaxed load; a new thread publishes itself, then waits for an access the
// renderer began before seeing it (it skips the state once it sees it).
void TakeOwnership() {
  const void* token = Self();
  if (IsSelf(g_owner.load(std::memory_order_relaxed))) [[likely]] return;
  g_owner.store(token, std::memory_order_seq_cst);
  ShadowOwnerSelf();
  g_state.owner_changes.fetch_add(1, std::memory_order_relaxed);
  while (g_access.load(std::memory_order_seq_cst)) std::this_thread::yield();
}

// Hook side, after a note: the renderer took the ownership over while this
// thread was writing (the guest did not serialize a device command of another
// thread against this Set*). Counted; the caller notes again under a fresh
// ownership so its slot reaches the next sync intact.
bool LostOwnership() {
  if (IsSelf(g_owner.load(std::memory_order_relaxed))) [[likely]] return false;
  g_state.note_races.fetch_add(1, std::memory_order_relaxed);
  TakeOwnership();
  return true;
}

void WriteSlot(int slot, const void* command, bool force) {
  auto [bytes, slot_size] = SlotBytes(g_state.slots, uint32_t(slot));
  std::memcpy(bytes, command, slot_size);
  const uint64_t bit = uint64_t{1} << slot;
  g_state.dirty |= bit;
  if (force) g_state.force |= bit;
}

}  // namespace

StateShared& State() { return g_state; }

bool StateBeginOwnerAccess(bool allow_unowned) {
  g_access.store(true, std::memory_order_seq_cst);
  const void* owner = g_owner.load(std::memory_order_seq_cst);
  if (IsSelf(owner) || (allow_unowned && !owner)) return true;
  g_access.store(false, std::memory_order_release);
  return false;
}

bool StateTakeOwnerAccess() {
  // Access first, then the owner: a hook that publishes itself after this
  // exchange sees the access and waits for its end.
  g_access.store(true, std::memory_order_seq_cst);
  const void* token = Self();
  if (IsSelf(g_owner.load(std::memory_order_seq_cst))) [[likely]] return false;
  const void* previous = g_owner.exchange(token, std::memory_order_seq_cst);
  ShadowOwnerSelf();
  return previous && previous != token;
}

void StateEndOwnerAccess() { g_access.store(false, std::memory_order_release); }

const void* StateTakeNoted() {
  // No thread holds a noted command -> nothing to read (check: the TLS value must be null).
  if (g_tls_free.load(std::memory_order_relaxed) &&
      g_noted_outstanding.load(std::memory_order_relaxed) == 0) [[likely]] {
    if (!g_tls_check.load(std::memory_order_relaxed)) return nullptr;
    g_tl_checked.fetch_add(1, std::memory_order_relaxed);
    if (t_noted) g_tl_bad.fetch_add(1, std::memory_order_relaxed);
  }
  const void* noted = t_noted;
  SetNoted(nullptr);
  return noted;
}

void StateSetTlsFree(bool on, bool check) {
  if (g_tls_free.load(std::memory_order_relaxed) != on) {
    // The caller (the owner thread, outside its hooks) keeps its ownership across the switch.
    const void* old_self = Self();
    g_tls_free.store(on, std::memory_order_seq_cst);
    const void* expected = old_self;
    g_owner.compare_exchange_strong(expected, Self(), std::memory_order_seq_cst);
  }
  if (on && check && !g_tls_check.load(std::memory_order_relaxed)) {
    // The shadow starts from the current owner: the caller, another thread, or none.
    const void* owner = g_owner.load(std::memory_order_seq_cst);
    g_owner_shadow.store(!owner ? nullptr : owner == Self() ? &t_token : kOtherOwner, std::memory_order_seq_cst);
  }
  g_tls_check.store(on && check, std::memory_order_relaxed);
}

void StateTlsTotals(uint64_t* checked, uint64_t* bad) {
  if (checked) *checked = g_tl_checked.load(std::memory_order_relaxed);
  if (bad) *bad = g_tl_bad.load(std::memory_order_relaxed);
}

uint32_t StateHookMode() { return g_state.hook_mode.load(std::memory_order_relaxed); }

void StateNoteSet(const void* command, size_t size, bool force, uint32_t mode) {
  const int slot = SlotOf(command, size);
  if (slot < 0) return;  // The renderer rejects it (the old path did too).
  TakeOwnership();
  WriteSlot(slot, command, force);
  if (LostOwnership()) [[unlikely]] WriteSlot(slot, command, true);
  g_state.notes.Add();
  if (mode == 1) SetNoted(command);
}

bool StateNoteDeclaration(const void* register_command, size_t size, uint32_t mode) {
  using gta4::RegisterVertexDeclarationCommand;
  if (!register_command || size != sizeof(RegisterVertexDeclarationCommand)) return false;
  // Mode 1 submits it right after (the old path decides).
  if (mode == 1) SetNoted(register_command);
  const auto& declaration = *static_cast<const RegisterVertexDeclarationCommand*>(register_command);
  TakeOwnership();
  if (!ValidDeclaration(declaration)) {
    // The renderer would reject it: nothing is registered and the Set resolves
    // whatever the handle already names, as in the old path.
    g_state.declaration_invalid.Add();
    return false;
  }
  RefreshDeclarations(g_state);
  auto [entry, inserted] = g_state.declarations.try_emplace(declaration.declaration);
  if (!inserted && entry->second.Equals(declaration)) {
    g_state.declaration_hits.Add();
    return false;
  }
  entry->second.Assign(declaration);
  g_state.declaration_new.Add();
  // Mode 2: the worker's only registration; mode 1: the shadow table's.
  g_state.registrations.push_back(declaration);
  return true;
}

}  // namespace quest_lean
