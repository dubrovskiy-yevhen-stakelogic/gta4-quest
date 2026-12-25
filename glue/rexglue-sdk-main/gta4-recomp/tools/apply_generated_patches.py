"""Applies the hand edits the Android build needs to freshly generated code.
Run after every code generation (idempotent).

  sub_8297CE78 walks two child tables (object+48+648+i*4) and reads each
  child's words at +100 and +108 straight away. A freed child, or a small
  integer left in the table, crashed the game in both walks. Each child
  pointer load is checked by a guard in
  src/android/android_stale_object_guard.cpp; a stale child takes the title's
  own path for a missing child:
    - second walk, `lwzx r24,r10,r11` at 0x8297D524:
      GTA4_StaleChildGuard, r24 = r11 (the empty-table path);
    - first walk, `lwzx r27,r10,r11` at 0x8297D254 (child
      00000762, fault at +100 = guest 0x8297D274): GTA4_StaleChildGuardFirstWalk,
      r27 = 0 (the title's null-child branch to 0x8297D410: next child).
  Each guard also gets the root manifold (the table base register, r11 =
  entry + 48) and the table index register (
  quest/phys/gta4_phys_guard.cpp checks the child against the manifold pool
  and logs the root). An edit made by an
  older version of this script (child argument only) is upgraded in place.

  Inlined free-stack pushes: sub_82998860
  (0x829990B4, an obsolete old child of a self-collision root) and
  sub_82946028 (0x82946248, the children of a probe's root) push
  manifold - 48 to the world manifold pool's free stack with their own
  inlined copy of sub_8293FC88, which no function hook sees. Their
  `stwx` .. `stw r11,8(pool)` are wrapped in
  `if (GTA4_PhysInlinePush(pool, manifold, root, site)) { ... }`
  (quest/phys/gta4_phys_guard.cpp: tracker mark, validity / double-push
  check; false = the push is skipped, the unlock runs either way).

  Statement insertions (INSERT_SITES): the
  self-collision child-table bound of sub_82998860 at its pair-loop top
  (`count >= 130 && GTA4_PhysSelfColFull(..)` -> the title's end-of-list
  exit), the per-run child-count maximum before its final copies
  (GTA4_PhysSelfColDone), and the null test of sub_829A34A8's allocate
  result (GTA4_PhysAllocNull -> the title's no-result exit).

  Bounds and lock checks (PHYS-1 / PHYS-2):
    - walk1_bound / walk2_bound (sub_8297CE78, INSERT_SITES): at each walk's
      next-slot test (`+124 - 1` compare), when the next slot index would be
      at or past the 130-slot child table, GTA4_PhysWalkBound may leave this
      root's walk by the title's own path (on to the next root), so no table
      slot past the table is loaded. Healthy roots never get there (one
      compare);
    - alloc_locked (sub_82952FD8) and release_locked (sub_8296DA90,
      INSERT_SITES): the guard's check right after the title's own pool-lock
      call, before it reads the free count / stack top / entry, so the value
      checked is the value it pops or pushes; the release guard may send the
      title to its unlock (it did the contained release itself);
    - sub_8293FC88's own push (PUSH_SITES, site 0x8293FCC4): wrapped like the
      inlined pushes, the room / value check under the title's lock.
    Each guard gets the caller's return address from the title's frame (its
    saved lr at r1 + 104, frame size checked).

  Memory barriers: code generated before the codegen lowered sync, lwsync,
  eieio and isync (src/codegen/builders/system.cpp) has only their comments.
  Each gets its REX_PPC_* fence (gta4_init.h) on the next line.

usage: apply_generated_patches.py <generated dir>
"""
import glob
import os
import re
import sys

BARRIERS = {"sync": "REX_PPC_SYNC", "lwsync": "REX_PPC_LWSYNC", "eieio": "REX_PPC_EIEIO",
            "isync": "REX_PPC_ISYNC"}
BARRIER_COMMENT = re.compile(r"^\t// (sync|lwsync|eieio|isync)\b[^\n]*\n(?!\tREX_PPC_)", re.M)

# One entry per child-table load in sub_8297CE78. `index` is the loop counter
# register the table index is built from (`addi r10,<index>,162`), `child` the
# register the load writes, `fallback(child, table)` the C++ value a stale
# child is replaced with (the title's own path for a missing child).
CHILD_SITES = (
    {
        "guard": "GTA4_StaleChildGuard",
        "index": "r22",
        "child": "r24",
        "comment": ("\t// Hand edit (tools/apply_generated_patches.py): a freed child takes the\n"
                    "\t// title's empty-table path below (r24 = r11) instead of faulting at +100.\n"),
        "fallback": lambda child, table: f"{table}.u64",
    },
    {
        "guard": "GTA4_StaleChildGuardFirstWalk",
        "index": "r25",
        "child": "r27",
        "comment": ("\t// Hand edit (tools/apply_generated_patches.py): a stale child (freed, or a\n"
                    "\t// small integer left in the table) takes the title's null-child path\n"
                    "\t// (r27 = 0: on to the next child) instead of faulting at +100.\n"),
        "fallback": lambda child, table: "0",
    },
)


def child_load_pattern(index, child):
    # The load follows `addi r10,<index>,162` / `rlwinm`; each register may be
    # in ctx or a local (volatile_as_local makes r10/r11 locals too).
    # Groups: 1 the whole load, 2 the index register, 3 child, 4 the table base
    # (r11 = the root manifold, entry + 48).
    return re.compile(
        rf"(\t// addi r10,{index},162\n\t(?:ctx\.)?r10\.s64 = ((?:ctx\.)?{index})\.s64 \+ 162;\n"
        rf"\t// rlwinm r10,r10,2,0,29\n[^\n]*\n"
        rf"\t// lwzx {child},r10,r11\n\t((?:ctx\.)?{child})\.u64 = "
        r"REX_LOAD_U32\((?:ctx\.)?r10\.u32 \+ ((?:ctx\.)?r11)\.u32\);\n)")


def decl(guard):
    return ('#if defined(__ANDROID__)\n'
            f'extern "C" bool {guard}(uint32_t child, uint32_t root, uint32_t index);\n'
            '#endif\n')


def old_decl(guard):
    # The declaration an older version of this script wrote (child only).
    return ('#if defined(__ANDROID__)\n'
            f'extern "C" bool {guard}(uint32_t child);\n'
            '#endif\n')


# One entry per inlined free-stack push. The wrapped block is the title's
# `stwx r9,..` .. `stw r11,8(<pool>)`; the value r9 = <child> - 48 is computed
# a few instructions before it (`addi r9,<child>,-48`), after the lock call.
# FRAME_112: a 112-byte frame, whose saved lr (r1 + 104) a guard gets as the caller (sub_8293FC88 below and
# the allocate / release sites of INSERT_SITES).
FRAME_112 = ("\t// stwu r1,-112(r1)\n", "\t// stw r12,-8(r1)\n")
PUSH_SITES = (
    {"func": "sub_82998860", "site": 0x829990B4, "pool": "r30", "child": "r26", "root": "r22"},
    {"func": "sub_82946028", "site": 0x82946248, "pool": "r31", "child": "r29", "root": "r27"},
    # sub_8293FC88 itself: its own push checked under its own lock; no root, so
    # the root argument carries the caller's return address (saved lr at r1 + 104) for the event lines
    {"func": "sub_8293FC88", "site": 0x8293FCC4, "pool": "r31", "child": "r30", "root": None,
     "root_expr": "REX_LOAD_U32(ctx.r1.u32 + 104)", "requires": FRAME_112,
     "note": "\t// (sub_8293FC88's own push: room / value checked under the title's lock;\n"
             "\t// root = the caller's lr)\n"},
)
PUSH_GUARD = "GTA4_PhysInlinePush"
PUSH_DECL = ('#if defined(__ANDROID__)\n'
             f'extern "C" bool {PUSH_GUARD}(uint32_t pool, uint32_t manifold, uint32_t root, uint32_t site);\n'
             '#endif\n')
PUSH_COMMENT = ("\t// Hand edit (tools/apply_generated_patches.py): inlined free-stack push, checked and\n"
                "\t// tracked by the physics manifold guard (false: the push is skipped).\n")


PUSH_EDIT_HEAD = re.compile(r"#if defined\(__ANDROID__\)\n\t// Hand edit \(tools/apply_generated_patches\.py\): "
                            r"inlined free-stack push[^\n]*\n(?:\t//[^\n]*\n)*\tif \(" + PUSH_GUARD +
                            r"\([^\n]*\{\n#endif\n")
PUSH_EDIT_TAIL = "#if defined(__ANDROID__)\n\t}\n#endif\n"


def push_block_pattern(child, pool):
    # Groups: 1 the wrapped block (stwx .. stw r11,8(pool)), 2 the pool expression.
    reg = r"(?:ctx\.)?"
    return re.compile(
        rf"\t// addi r9,{child},-48\n\t{reg}r9\.s64 = {reg}{child}\.s64 \+ -48;\n"
        r"(?:\t// [^\n]*\n\t[^\n]*\n){0,3}?"
        r"(\t// stwx r9,r1[01],r1[01]\n\tREX_STORE_U32\([^\n]*\);\n"
        rf"\t// lwz r11,8\({pool}\)\n[^\n]*\n"
        r"\t// addi r11,r11,1\n[^\n]*\n"
        rf"\t// stw r11,8\({pool}\)\n\tREX_STORE_U32\(({reg}{pool})\.u32 \+ 8, {reg}r11\.u32\);\n)")


def reg_expr(body, reg):
    # A register the function keeps in a local (non-volatile / volatile_as_local) or in ctx.
    return reg if re.search(rf"(?<![.\w]){reg}\.(?:u|s)64 =", body) else f"ctx.{reg}"


def push_edit(site, pool, child, root):
    root_arg = site.get("root_expr") or (f"{root}.u32" if root else "0u")
    call = f"\tif ({PUSH_GUARD}({pool}.u32, {child}.u32, {root_arg}, 0x{site['site']:08X}u)) {{\n"
    head = "#if defined(__ANDROID__)\n" + PUSH_COMMENT + site.get("note", "") + call + "#endif\n"
    tail = "#if defined(__ANDROID__)\n\t}\n#endif\n"
    return head, tail


def patch_inline_pushes(text):
    """Returns (text, messages) with every PUSH_SITES push in this file wrapped;
    None for text without any of those functions. Raises ValueError when a
    site's block is not found exactly once, or an edit is there in another form."""
    messages = []
    found = False
    for site in PUSH_SITES:
        start = text.find(f"DEFINE_REX_FUNC({site['func']})")
        if start < 0:
            continue
        found = True
        end = text.find("\nDEFINE_REX_FUNC(", start + 1)
        end = len(text) if end < 0 else end
        original = text[start:end]
        # Patched before: take the edit out and make it again (same text = already patched).
        body = PUSH_EDIT_HEAD.sub("", original)
        body = body.replace(PUSH_EDIT_TAIL, "") if body != original else body
        if PUSH_GUARD in body:
            raise ValueError(f"{site['func']}: {PUSH_GUARD} edit in an unexpected form")
        for required in site.get("requires", ()):
            if required not in body:
                raise ValueError(f"{site['func']}: expected {required.strip()}")
        matches = list(push_block_pattern(site["child"], site["pool"]).finditer(body))
        if len(matches) != 1:
            raise ValueError(f"{site['func']}: expected one inlined free-stack push, found {len(matches)}")
        match = matches[0]
        pool, child = match.group(2), reg_expr(body, site["child"])
        root = reg_expr(body, site["root"]) if site["root"] else None
        head, tail = push_edit(site, pool, child, root)
        body = body[:match.start(1)] + head + match.group(1) + tail + body[match.end(1):]
        text = text[:start] + body + text[end:]
        regs = f"({pool}, {child}, {root or ('lr' if site.get('root_expr') else '-')})"
        if body == original:
            messages.append(f"{site['func']}: already patched")
        elif PUSH_GUARD in original:
            messages.append(f"{site['func']}: upgraded {regs}")
        else:
            messages.append(f"{site['func']}: applied {regs}")
    if not found:
        return None
    # The declaration right after the first line (rewritten each run).
    text = text.replace(PUSH_DECL, "")
    first = text.index("\n") + 1
    return text[:first] + PUSH_DECL + text[first:], messages


# Statement insertions (phys-guard-3). Each edit is one `#if defined(__ANDROID__)` block whose first
# line carries its tag `[name]`, inserted right after `anchor` (found exactly once in the function);
# `exit` (optional) finds the title's own goto target the edit jumps to, and `exit_head` is what must
# follow that label.
#   selfcol_full (sub_82998860, pair-loop top): the child count (r1+84) has no bound there; at 130 the
#     guard may leave the loop by the title's exit for the end of the pair list (sub_829C06A0 stops at
#     its own `cmpwi r11,130`). Healthy cost: one frame load and a compare.
#   selfcol_done (sub_82998860, before the final copies): per-run maximum of the child count.
#   alloc_null (sub_829A34A8, after its allocate): the result goes to sub_8296DB98 with no null test;
#     a null result may leave by the title's exit for a query without result (r3 = 0).
SELFCOL_BOUND = 130  # = quest_phys::kSelfColBound (bound by test_apply_generated_patches.py)
TABLE_SLOTS = 130  # = quest_phys::kTableCapacity (bound by test_apply_generated_patches.py)
# The walks' next-slot test, and the checks right after the
# title's own pool-lock call in allocate / release (FRAME_112 above: the guard gets the saved lr as the caller).


def walk_bound_site(walk, index, root, tail, exit_head):
    test = (rf"\t// lwz r11,124\(r11\)\n[^\n]*\n\t// addi r11,r11,-1\n[^\n]*\n"
            rf"\t// cmpw cr6,{index},r11\n[^\n]*\n\t// bge cr6,0x[0-9a-f]{{8}}\n")
    return {
        "name": f"walk{walk}_bound",
        "func": "sub_8297CE78",
        "guard": "GTA4_PhysWalkBound",
        "decl": "bool GTA4_PhysWalkBound(uint32_t root, uint32_t next_index, int walk)",
        "anchor": re.compile(test + r"\tif \(!cr6\.lt\) goto loc_[0-9A-F]{8};\n(?=" + tail + ")"),
        "exit": re.compile(test + r"\tif \(!cr6\.lt\) goto (loc_[0-9A-F]{8});\n" + tail),
        "exit_head": exit_head,
        "regs": (index, root),
        "text": (f"\t// Hand edit (tools/apply_generated_patches.py) [walk{walk}_bound]: the next child slot would be\n"
                 f"\t// at or past the {TABLE_SLOTS}-slot table (+124 above {TABLE_SLOTS}). True: on to the next root, the\n"
                 "\t// title's own path.\n"
                 f"\tif ({{{index}}}.s32 >= {TABLE_SLOTS - 1} && "
                 f"GTA4_PhysWalkBound({{{root}}}.u32 + 48, {{{index}}}.u32 + 1, {walk}))\n"
                 "\t\tgoto {exit};\n"),
    }


def lock_call_anchor(lr, ahead):
    # right after the title's own pool-lock call (sub_8285FF50(r1 + 80, pool + 12))
    return re.compile(rf"\t// bl 0x8285ff50\n\tctx\.lr = {lr};\n[^\n]*sub_8285FF50\(ctx, base\)[^\n]*\n(?={ahead})")


INSERT_SITES = (
    {
        "name": "selfcol_full",
        "func": "sub_82998860",
        "guard": "GTA4_PhysSelfColFull",
        "decl": "bool GTA4_PhysSelfColFull(uint32_t root, uint32_t collider, uint32_t count, uint32_t pair_index)",
        "anchor": re.compile(r"^loc_[0-9A-F]{8}:\n(?=\t// lwz r11,724\(r21\)\n[^\n]*\n\t// lwzx r25,r11,r30\n)", re.M),
        "exit": re.compile(r"\t// lwzx r25,r11,r30\n[^\n]*\n\t// cmpwi cr6,r25,-1\n[^\n]*\n"
                           r"\t// beq cr6,0x[0-9a-f]{8}\n\tif \(cr6\.eq\) goto (loc_[0-9A-F]{8});\n"),
        "exit_head": "\t// lwz r11,124(r22)\n",
        "regs": ("r21", "r22"),
        "text": ("\t// Hand edit (tools/apply_generated_patches.py) [selfcol_full]: the child table has 130 slots\n"
                 "\t// and this function never tests its count (sub_829C06A0 does: cmpwi r11,130). True: take no\n"
                 "\t// more pairs - the title's own exit at the end of the pair list.\n"
                 f"\tif (int32_t(REX_LOAD_U32(ctx.r1.u32 + 84)) >= {SELFCOL_BOUND} &&\n"
                 "\t    GTA4_PhysSelfColFull({r22}.u32, {r21}.u32, REX_LOAD_U32(ctx.r1.u32 + 84), "
                 "REX_LOAD_U32(ctx.r1.u32 + 88)))\n"
                 "\t\tgoto {exit};\n"),
    },
    {
        "name": "selfcol_done",
        "func": "sub_82998860",
        "guard": "GTA4_PhysSelfColDone",
        "decl": "void GTA4_PhysSelfColDone(uint32_t root, uint32_t collider, uint32_t count, uint32_t pairs_seen)",
        "anchor": re.compile(r"^loc_[0-9A-F]{8}:\n\t// lwz r30,84\(r1\)\n\t(?:ctx\.)?r30\.u64 = "
                             r"REX_LOAD_U32\(ctx\.r1\.u32 \+ 84\);\n(?=\t// addi r4,r1,1008\n)", re.M),
        "regs": ("r21", "r22", "r30"),
        "text": ("\t// Hand edit (tools/apply_generated_patches.py) [selfcol_done]: per-run maximum of the child\n"
                 "\t// count before the final copies write it (an event above 130).\n"
                 "\tGTA4_PhysSelfColDone({r22}.u32, {r21}.u32, {r30}.u32, REX_LOAD_U32(ctx.r1.u32 + 88));\n"),
    },
    {
        "name": "alloc_null",
        "func": "sub_829A34A8",
        "guard": "GTA4_PhysAllocNull",
        "decl": "bool GTA4_PhysAllocNull(uint32_t site)",
        "anchor": re.compile(r"\t// bl 0x82952fd8\n\tctx\.lr = 0x829A3558;\n[^\n]*sub_82952FD8\(ctx, base\)[^\n]*\n"
                             r"\t// mr r20,r3\n\t(?:ctx\.)?r20\.u64 = ctx\.r3\.u64;\n(?=\t// bl 0x8296db98\n)"),
        "exit": re.compile(r"\t// cmpwi cr6,r27,-1\n[^\n]*\n\t// beq cr6,0x[0-9a-f]{8}\n"
                           r"\tif \(cr6\.eq\) goto (loc_[0-9A-F]{8});\n"),
        "exit_head": "\t// li r3,0\n",
        "regs": ("r20",),
        "site": 0x829A3558,
        "text": ("\t// Hand edit (tools/apply_generated_patches.py) [alloc_null]: allocate returned 0 (pool\n"
                 "\t// empty); the title would reset manifold 0. True: its exit for a query without result.\n"
                 "\tif (!{r20}.u32 && GTA4_PhysAllocNull(0x{site:08X}u))\n"
                 "\t\tgoto {exit};\n"),
    },
    walk_bound_site(1, "r25", "r26", r"\t// addi r25,r25,1\n", "\t// addi r10,r26,16\n"),
    walk_bound_site(2, "r22", "r23", r"\t// lwz r24,88\(r31\)\n[^\n]*\n\t// addi r22,r22,1\n",
                    "\t// addi r10,r23,16\n"),
    {
        "name": "alloc_locked",
        "func": "sub_82952FD8",
        "guard": "GTA4_PhysAllocLocked",
        "decl": "void GTA4_PhysAllocLocked(uint32_t pool, uint32_t lr)",
        "anchor": lock_call_anchor("0x82953000", r"\t// clrlwi r11,r30,24\n"),
        "requires": FRAME_112 + ("\t// mr r31,r3\n", "\t// addi r4,r31,12\n"),
        "regs": ("r31",),
        "text": ("\t// Hand edit (tools/apply_generated_patches.py) [alloc_locked]: the free-stack top checked\n"
                 "\t// under the title's own pool lock, before it reads free / reserve / top;\n"
                 "\t// a bad top is discarded / a bad count clamped there.\n"
                 "\tGTA4_PhysAllocLocked({r31}.u32, REX_LOAD_U32(ctx.r1.u32 + 104));\n"),
    },
    {
        "name": "release_locked",
        "func": "sub_8296DA90",
        "guard": "GTA4_PhysReleaseLocked",
        "decl": "bool GTA4_PhysReleaseLocked(uint32_t pool, uint32_t entry, uint32_t lr)",
        "anchor": lock_call_anchor("0x8296DAB8", r"\t// addi r9,r30,48\n"),
        "exit": re.compile(r"\t// stw r11,8\(r31\)\n[^\n]*\n\t// b 0x[0-9a-f]{8}\n\tgoto (loc_[0-9A-F]{8});\n"),
        "exit_head": "\t// addi r3,r1,80\n",
        "requires": FRAME_112 + ("\t// mr r31,r3\n", "\t// mr r30,r4\n", "\t// addi r4,r31,12\n"),
        "regs": ("r30", "r31"),
        "text": ("\t// Hand edit (tools/apply_generated_patches.py) [release_locked]: the release checked under\n"
                 "\t// the title's own pool lock, before it reads the entry. False: the\n"
                 "\t// guard did the contained release, on to the title's unlock.\n"
                 "\tif (!GTA4_PhysReleaseLocked({r31}.u32, {r30}.u32, REX_LOAD_U32(ctx.r1.u32 + 104)))\n"
                 "\t\tgoto {exit};\n"),
    },
)
INSERT_NAMES = "|".join(site["name"] for site in INSERT_SITES)
INSERT_EDIT = re.compile(r"#if defined\(__ANDROID__\)\n\t// Hand edit \(tools/apply_generated_patches\.py\) "
                         rf"\[(?:{INSERT_NAMES})\][^\n]*\n(?:\t[^\n]*\n)*?#endif\n")
INSERT_DECL = re.compile(r"#if defined\(__ANDROID__\)\n(?:extern \"C\" [^\n]*\b(?:"
                         + "|".join(site["guard"] for site in INSERT_SITES) + r")\([^\n]*\n)+#endif\n")


def insert_decl(guards):
    decls = dict.fromkeys(site["decl"] for site in INSERT_SITES if site["guard"] in guards)  # one per guard
    lines = "".join(f'extern "C" {d};\n' for d in decls)
    return "#if defined(__ANDROID__)\n" + lines + "#endif\n"


def insert_edit(site, body):
    regs = {reg: reg_expr(body, reg) for reg in site["regs"]}
    fields = dict(regs)
    if "exit" in site:
        exits = site["exit"].findall(body)
        if len(exits) != 1:
            raise ValueError(f"{site['func']} [{site['name']}]: expected one exit branch, found {len(exits)}")
        if f"\n{exits[0]}:\n{site['exit_head']}" not in body:
            raise ValueError(f"{site['func']} [{site['name']}]: exit {exits[0]} is not followed by "
                             f"{site['exit_head'].strip()}")
        fields["exit"] = exits[0]
    for required in site.get("requires", ()):
        if required not in body:
            raise ValueError(f"{site['func']} [{site['name']}]: expected {required.strip()}")
    if "site" in site:
        fields["site"] = site["site"]
    text = site["text"]
    for key, value in fields.items():
        text = text.replace("{" + key + ":08X}", f"{value:08X}" if isinstance(value, int) else str(value))
        text = text.replace("{" + key + "}", str(value))
    return "#if defined(__ANDROID__)\n" + text + "#endif\n"


def patch_insert_sites(text):
    """Returns (text, messages) with every INSERT_SITES edit made whose function is in this file; None
    for text without any of them. Raises ValueError when an anchor or exit is not found exactly once.
    The declarations go right after the first line and the other patchers' declaration blocks there
    (PUSH_DECL, the child guards), so the patchers leave each other's output unchanged."""
    messages = []
    guards = []
    for func in dict.fromkeys(site["func"] for site in INSERT_SITES):
        start = text.find(f"DEFINE_REX_FUNC({func})")
        if start < 0:
            continue
        end = text.find("\nDEFINE_REX_FUNC(", start + 1)
        end = len(text) if end < 0 else end
        original = text[start:end]
        body = INSERT_EDIT.sub("", original)
        stripped = body  # (two sites may share a guard: test the function without any of these edits)
        for site in INSERT_SITES:
            if site["func"] != func:
                continue
            if site["guard"] in stripped:
                raise ValueError(f"{func} [{site['name']}]: {site['guard']} edit in an unexpected form")
            matches = list(site["anchor"].finditer(body))
            if len(matches) != 1:
                raise ValueError(f"{func} [{site['name']}]: expected one anchor, found {len(matches)}")
            edit = insert_edit(site, body)
            at = matches[0].end()
            body = body[:at] + edit + body[at:]
            guards.append(site["guard"])
            if edit in original:
                messages.append(f"{func} [{site['name']}]: already patched")
            elif site["guard"] in original:
                messages.append(f"{func} [{site['name']}]: upgraded")
            else:
                messages.append(f"{func} [{site['name']}]: applied")
        text = text[:start] + body + text[end:]
    if not guards:
        return None
    text = INSERT_DECL.sub("", text)
    # after the first line and the other patchers' declaration blocks there (PUSH_DECL, the child guards)
    at = text.index("\n") + 1
    known = [PUSH_DECL] + [decl(site["guard"]) for site in CHILD_SITES]
    moved = True
    while moved:
        moved = False
        for block in known:
            if text.startswith(block, at):
                at += len(block)
                moved = True
    return text[:at] + insert_decl(guards) + text[at:], messages


def add_barrier_fences(text):
    return BARRIER_COMMENT.subn(lambda m: m.group(0) + "\t%s();\n" % BARRIERS[m.group(1)], text)


def patch_child_guards(text):
    """Returns (text, messages) with every CHILD_SITES guard in sub_8297CE78;
    None for text without that function. Raises ValueError when a site's load
    is not found exactly once."""
    start = text.find("DEFINE_REX_FUNC(sub_8297CE78)")
    if start < 0:
        return None
    end = text.find("\nDEFINE_REX_FUNC(", start + 1)
    end = len(text) if end < 0 else end
    body = text[start:end]
    messages = []
    needed = []
    for site in CHILD_SITES:
        guard = site["guard"]
        needed.append(guard)
        matches = list(child_load_pattern(site["index"], site["child"]).finditer(body))
        if len(matches) != 1:
            raise ValueError(f"sub_8297CE78: expected one {site['child']} child-table load, "
                             f"found {len(matches)}")
        match = matches[0]
        index, child, table = match.group(2), match.group(3), match.group(4)
        line = (f"\tif (!{guard}({child}.u32, {table}.u32, {index}.u32)) "
                f"{child}.u64 = {site['fallback'](child, table)};\n")
        if f"{guard}(" in body:
            # Patched before: keep it, or upgrade an older call (child only).
            found = re.findall(rf"\tif \(!{guard}\([^\n]*;\n", body)
            if len(found) != 1:
                raise ValueError(f"sub_8297CE78: expected one {guard} edit, found {len(found)}")
            if found[0] == line:
                messages.append(f"{guard}: already patched")
            else:
                body = body.replace(found[0], line)
                messages.append(f"{guard}: upgraded ({child}, {table}, {index})")
            continue
        edit = "#if defined(__ANDROID__)\n" + site["comment"] + line + "#endif\n"
        body = body[:match.end()] + edit + body[match.end():]
        messages.append(f"{guard}: applied ({child})")
    text = text[:start] + body + text[end:]
    # The declarations, in CHILD_SITES order, right after #include "gta4_init.h"
    # (rewritten each run, so code patched by an older version ends up the same).
    for guard in needed:
        text = text.replace(decl(guard), "").replace(old_decl(guard), "")
    first = text.index("\n") + 1
    text = text[:first] + "".join(decl(guard) for guard in needed) + text[first:]
    return text, messages


def main(argv):
    if len(argv) != 2:
        sys.exit(__doc__)
    gen = argv[1]
    paths = sorted(glob.glob(os.path.join(gen, "gta4_recomp.*.cpp")))

    fenced = 0
    for path in paths:
        text = open(path, encoding="utf-8").read()
        text, n = add_barrier_fences(text)
        if n:
            open(path, "w", encoding="utf-8", newline="").write(text)
            fenced += n
    print(f"memory barriers: {fenced} fences added")

    applied = 0
    for path in paths:
        text = open(path, encoding="utf-8").read()
        try:
            result = patch_child_guards(text)
        except ValueError as error:
            sys.exit(str(error))
        if result is None:
            continue
        patched, messages = result
        if patched != text:
            open(path, "w", encoding="utf-8", newline="").write(patched)
        for message in messages:
            print(f"{os.path.basename(path)}: sub_8297CE78 {message}")
        applied += 1
    if not applied:
        sys.exit("sub_8297CE78 not found")

    done = set()
    for path in paths:
        text = open(path, encoding="utf-8").read()
        try:
            result = patch_inline_pushes(text)
        except ValueError as error:
            sys.exit(str(error))
        if result is None:
            continue
        patched, messages = result
        if patched != text:
            open(path, "w", encoding="utf-8", newline="").write(patched)
        for message in messages:
            print(f"{os.path.basename(path)}: {message}")
            done.add(message.split(":")[0])
    missing = [site["func"] for site in PUSH_SITES if site["func"] not in done]
    if missing:
        sys.exit("inlined free-stack push not found: " + ", ".join(missing))

    done = set()
    for path in paths:
        text = open(path, encoding="utf-8").read()
        try:
            result = patch_insert_sites(text)
        except ValueError as error:
            sys.exit(str(error))
        if result is None:
            continue
        patched, messages = result
        if patched != text:
            open(path, "w", encoding="utf-8", newline="").write(patched)
        for message in messages:
            print(f"{os.path.basename(path)}: {message}")
            done.add(message.split(":")[0])
    missing = [f"{site['func']} [{site['name']}]" for site in INSERT_SITES
               if f"{site['func']} [{site['name']}]" not in done]
    if missing:
        sys.exit("statement insertion site not found: " + ", ".join(missing))


if __name__ == "__main__":
    main(sys.argv)
