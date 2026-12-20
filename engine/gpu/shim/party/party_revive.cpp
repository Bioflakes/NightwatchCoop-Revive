// SPDX-License-Identifier: GPL-3.0-or-later
// Down and revive, the game side (party_revive.h; the decisions, numbers and wire format are party_revive_rules.h).
//
// The game asks IsNoDead (guest 0x01A57923 is its one exit) for every character whenever HP may have reached 0.
// Our value filter answers for the local hunter only: a lethal check with the rule on holds the hunter at 1 HP, and
// that first hold is the down. The tick (main thread) then owns the DownState, the pad mask, the downed pose, the state
// event for the party and every way the down ends (revive, or the game's own death). Offsets are ours (bbhost -
// 0x400000), 1.09 eboot; every hook compares the original bytes first (coop_hooks.h).
#include "party_revive.h"

#include "coop_hooks.h"
#include "hit_effects.h"
#include "party_async_io.h"
#include "party_b2.h"
#include "party_balance.h"
#include "party_enemy_census.h"
#include "party_hud.h"
#include "party_invade.h"
#include "party_link.h"
#include "party_pvp_rules.h"
#include "party_runtime.h"
#include "party_start.h"
#include "party_status.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <cmath>
#include <utility>
#include <vector>

extern "C" {
void runtime_pad_revive_mask(std::uint32_t buttons);  // src/runtime_pad.c
std::uint32_t runtime_pad_raw_buttons(void);
void runtime_pad_revive_hold_move(int on);
}

namespace coop::revive {
namespace {

using u32 = std::uint32_t;
using i64 = std::int64_t;

constexpr u64 kNoDeadExit = 0x01A57923;    // mov al, r14b; add rsp, 8 (IsNoDead's one exit)
constexpr u64 kNoDeadResume = 0x01A5792A;  // the instruction after them
constexpr u64 kSlotWorldChrMan = 0x553e878;
constexpr u64 kSlotGsm = 0x5556678;  // WorldTransitionState: +0x1522 "the local player died"
constexpr int kPoseDelayMs = 100;  // the hit's own reaction first
constexpr int kAnimDown = 101280;    // down to the ground; the behaviour goes on to the held 101281 by itself
constexpr int kPoseRetryMs = 300;  // between requests while the hunter is not shown in the pose
constexpr int kAnimGetUp = 101282;   // the same set's way up
constexpr int kLandMaxMs = 8000;     // the down timer starts by then even if the held pose never showed
constexpr int kGetUpDelayMs = 350;   // the reviving swing's own flinch first
constexpr int kGetUpStartMs = 2200;  // the get-up must be shown by now, or the controls come back
constexpr int kGetUpHeldMs = 500;    // dropped sooner than this: a late hit's flinch took it, ask again
constexpr int kGetUpMaxMs = 4000;    // the controls come back after this even if it still shows
constexpr int kGetUpRetryMs = 150;
constexpr int kGetUpSafeMs = 500;    // the grace outlasts the get-up by this
constexpr u32 kPadCircle = 0x2000;
constexpr u32 kPadOptions = 0x0008;
constexpr float kVoidDrop = 30.0f;  // metres below the last safe ground: falling out of the world

void Log(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void Log(const char* fmt, ...) {
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    coop::asyncio::Print(std::string("Party: revive: ") + line + "\n");
}

template <class T>
T Field(u64 base, u64 off, T fallback = T{}) {
    T v{};
    return base && SafeGet(base + off, &v) ? v : fallback;
}

// ---- Shared between the filter (the game's thread, at hit time) and the tick (main thread) ----
std::atomic<bool> g_rule_on{false}, g_in_session{false}, g_invasion{false}, g_friendly_fire{false};
std::atomic<bool> g_down{false}, g_grace{false}, g_in_void{false};
std::atomic<i64> g_down_at_ms{0};
std::atomic<u64> g_local_data{0};  // the local player's data module (0 = none): the filter answers for no other chr
std::atomic<bool> g_lamp_rest{false};
std::atomic<bool> g_dead{false};  // the down ended in death: no new down until the hunter lives again
std::mutex g_chr_mu;
std::vector<u64> g_member_chrs;  // the other members' chrs on this game

/// IsNoDead's answer. rdi = the data module (HP at +0xF8), rsi = (return address << 8) | the game's answer.
BB_COOP_SYSV u64 NoDeadFilter(u64 module, u64 packed) {
    const bool answer = (packed & 0xff) != 0;
    const u64 local = g_local_data.load(std::memory_order_relaxed);
    if (!local || module != local) return answer ? 1 : 0;  // the game asks for every character, enemies included
    if (g_dead.load()) return answer ? 1 : 0;
    const u64 ret = packed >> 8;
    const u64 base = Guest(0);
    const LethalCheck check = ClassifyCaller(ret >= base ? ret - base : 0);
    const int hp = Field<int>(module, 0xf8, 1);
    std::vector<u64> chrs;
    {
        std::lock_guard<std::mutex> lk(g_chr_mu);
        chrs = g_member_chrs;
    }
    const bool friendly_kill =
        TeammateKill(g_friendly_fire.load(), static_cast<u64>(hiteffects::CurrentAttacker()), chrs);
    const bool may = MayGoDown(g_rule_on.load(), g_in_session.load(), g_invasion.load(), friendly_kill);
    const bool held = g_down.load() || g_grace.load();
    const bool keep = KeepAlive(check, hp, may, held, answer, g_in_void.load());
    if (keep && !answer && !held) {  // a hold caused by may_go_down alone: this lethal check is the down
        g_down_at_ms.store(party::hud::NowMs());
        g_down.store(true);
    }
    return keep ? 1 : 0;
}

int HpOf(u64 dm);
int CurrentAnim(u64 chr);
void SetHp(u64 dm, int hp);

// ---- Revive hits: the local player's strikes on a downed teammate, and the grace guard (hit_effects' observer) ----
std::atomic<u64> g_local_player{0};                  // the local PlayerIns (0 = none)
std::array<std::atomic<u64>, kMaxSlots> g_slot_chr{};  // each member's PlayerIns here, by party slot (0 = none)
std::array<std::atomic<bool>, kMaxSlots> g_slot_down{};  // that member lies downed: open to strikes
std::array<std::atomic<bool>, kMaxSlots> g_slot_shut{};  // that member is still falling: nothing hits
std::atomic<bool> g_local_shut{false};                  // the local hunter is falling or getting up: nothing hits
std::atomic<i64> g_r2_release{0}, g_l2_last{0};
std::atomic<int> g_r2_hold{0};
std::atomic<int> g_log_second{0}, g_log_count{0};
thread_local int t_grace_hp = -1;

bool EventLog() {
    static const bool on = [] {
        const char* v = std::getenv("BB_PARTY_DOWN_REVIVE_LOG");
        return v && v[0] == '1';
    }();
    return on;
}

// A per-event line (BB_PARTY_DOWN_REVIVE_LOG=1, at most 10 a second).
bool EventLogDue() {
    if (!EventLog()) return false;
    const int sec = static_cast<int>(party::hud::NowMs() / 1000);
    if (g_log_second.exchange(sec) != sec) g_log_count.store(0);
    return g_log_count.fetch_add(1) < 10;
}

/// The weapon category in a hand of the chr (record +0xF0 of the ChrIns: left +4, right +8), -1 when unreadable.
int HandCategory(u64 chr, bool left) {
    const u64 ins = Field<u64>(Field<u64>(Field<u64>(chr, 0x3b0), 0x30), 8);
    const u64 record = Field<u64>(ins, 0xf0);
    return Field<int>(record, left ? 4 : 8, -1);
}

int StrikeSlot(u64 chr) {
    for (int i = 0; i < kMaxSlots; ++i)
        if (g_slot_chr[i].load() == chr && g_slot_down[i].load()) return i;
    return -1;
}

/// One strike of ours on a downed member's body (from the game's hit gate or its hit handler, whichever sees it): the revive
/// amount for our weapon, sent to the host. One swing reaches the gate through several hit bodies and both hooks, so
/// strikes on one target within 250 ms count once.
void RegisterStrike(int target, u64 local) {
    static std::array<std::atomic<i64>, kMaxSlots> last{};
    if (target < 0 || target >= kMaxSlots) return;
    const i64 at = party::hud::NowMs();
    i64 prev = last[target].load();
    if (at - prev < 250 || !last[target].compare_exchange_strong(prev, at)) return;
    const i64 now = at;
    WeaponClass wc;
    // A heuristic (down_revive.md, limits): an L2 press within 300 ms makes it a left-hand strike, also for a right-hand swing just after.
    if (now - g_l2_last.load() <= 300) {  // L2 held: the left hand (a firearm; the torch and the shield count Light)
        wc = ClassForCategory(HandCategory(local, true));
        if (wc != WeaponClass::Gun) wc = WeaponClass::Light;
    } else {
        wc = ClassForCategory(HandCategory(local, false));
    }
    const Attack atk = AttackFromR2(now, g_r2_release.load(), g_r2_hold.load());
    const int amount = ReviveDamage(wc, atk);
    party::PartyLink* link = party::runtime_link();
    if (!link) return;
    HitMsg m;
    m.target = target;
    m.amount = amount;
    link->post_event(link->is_host() ? target : party::kHostSlot, kHitEvent, ToJson(m));
    if (EventLogDue()) Log("hit on slot %d: class %d attack %d = %d", target, static_cast<int>(wc), static_cast<int>(atk), amount);
}

void HitObserverFn(u64 damage_module, u64 attacker, u64 /*record*/, bool after) {
    const u64 local = g_local_player.load();
    u64 chr = 0;
    if (!local || !SafeGet(damage_module + 8, &chr) || !chr) return;
    if (!after) {  // the grace: no damage for a moment after a revive
        t_grace_hp = chr == local && g_grace.load() ? HpOf(g_local_data.load()) : -1;
        return;
    }
    if (chr == local) {
        const u64 dm = g_local_data.load();
        if (t_grace_hp >= 0 && dm && HpOf(dm) < t_grace_hp) {
            SetHp(dm, t_grace_hp);
            if (EventLogDue()) Log("grace kept HP %d against a hit", t_grace_hp);
        }
        t_grace_hp = -1;
        return;
    }
    if (attacker != local) return;
    const int target = StrikeSlot(chr);
    if (target < 0) return;
    RegisterStrike(target, local);
}

// ---- The game's hit gate ----
// 0x18B79E0 is the step of a hit record before the damage module (rdi = the record, rsi = the defender's chr, rdx = the
// attacking side's object). A strike on a downed member's copy reaches it, but is dropped inside it on the downed body
// (the hit handler 0x1A2A770 is never called for it; measured on the other game's copy: the record names the copy and the
// gate is reached, before and during the pose). So the gate is where a strike on the body is counted: its attacker
// side naming the local player.
constexpr u64 kHitGate = 0x18b79e0;
using GateFn = u64(BB_COOP_SYSV*)(u64, u64, u64, u64, u64, u64);
GateFn g_gate = nullptr;

/// The attacking side's object (the gate's third argument) is, or holds in its first 0x20 words, the local player.
bool AttackerIsLocal(u64 side, u64 local) {
    if (!side || !local) return false;
    if (side == local) return true;
    u64 words[0x20];
    if (!SafeRead(side, words, sizeof words)) return false;
    for (u64 w : words)
        if (w == local) return true;
    return false;
}

/// The gate with the refusal lifted for our strike on a downed body. The downed pose marks the chr's damage data +0x1BC with
/// bit 1, which 0x1A29C40 answers "may not be hit" to (measured: flags 00000002 on a posed copy, every check 0), so
/// no blood, sound or flinch. Bits 0 and 1 (the check's two refusals) are clear for the length of the call only.
u64 OpenGate(bool strike, u64 a0, u64 a1, u64 a2, u64 a3, u64 a4, u64 a5) {
    const u64 at = strike ? Field<u64>(Field<u64>(a1, 0x3b0), 0x08) : 0;
    u32 before = 0, now = 0;
    u32 held = at && SafeGet(at + 0x1bc, &before) ? before & 3u : 0u;
    if (held) {
        const u32 open = before & ~held;
        if (!SafeWrite(at + 0x1bc, &open, sizeof open)) held = 0;
    }
    const u64 r = g_gate(a0, a1, a2, a3, a4, a5);
    if (held && SafeGet(at + 0x1bc, &now)) {  // only the lifted bits go back: the hit may have changed others
        const u32 closed = now | held;
        SafeWrite(at + 0x1bc, &closed, sizeof closed);
    }
    return r;
}

/// Falling down and getting up, a hunter takes no hit from anyone: the fall (state and animation) and the way up,
/// ours and the members' copies here (their animation is replicated).
bool Untouchable(u64 chr) {
    if (!chr) return false;
    bool player = chr == g_local_player.load();
    if (player && g_local_shut.load()) return true;
    for (int i = 0; !player && i < kMaxSlots; ++i) {
        if (g_slot_chr[i].load() != chr) continue;
        if (g_slot_shut[i].load()) return true;
        player = true;
    }
    if (!player) return false;
    const int anim = CurrentAnim(chr);
    return anim == kAnimDown || anim == kAnimGetUp;
}

BB_COOP_SYSV u64 HitGateWrap(u64 a0, u64 a1, u64 a2, u64 a3, u64 a4, u64 a5) {
    bool strike = false;
    if (g_rule_on.load()) {
        if (Untouchable(a1)) return 0;  // the gate's own "no hit" answer
        const int slot = StrikeSlot(a1);
        const u64 local = g_local_player.load();
        strike = slot >= 0 && AttackerIsLocal(a2, local);
        if (strike) RegisterStrike(slot, local);
    }
    return OpenGate(strike, a0, a1, a2, a3, a4, a5);
}

// ---- Hits land, enemies look away (main thread) ----
// A downed member's copy here takes team 21 (hits land on it as on a hostile, so strikes register with friendly fire
// off); every enemy this game runs lets go of the downed hunters and goes for a standing one. Offsets as in
// Yharnam Together's ForgetDownedTargets; every read and write is a safe access, a wrong layout only does nothing.
constexpr u64 kChrTeam = 0x88;
constexpr u32 kDownedTeam = 21;
constexpr u64 kEnemyTargetingVt = 0x0531B9F0, kBaseTargetingVt = 0x05366280;
constexpr u64 kAddTarget = 0x012B2960;
constexpr float kForgottenTimer = 1.0e-4f;
constexpr float kFightRangeM = 30.0f;
constexpr int kFightOnTicks = 120;  // about 4 s at 30 Hz

struct Swap {
    u64 chr = 0;
    u32 team = 0;
};
std::array<Swap, kMaxSlots> g_swap{};
std::vector<std::pair<u32, int>> g_fight_on;  // enemy handle, ticks left

struct Hunter {
    u64 chr;
    float pos[3];
};

u64 TargetingOf(u64 enemy) {
    const u64 t = Field<u64>(Field<u64>(Field<u64>(enemy, 0x3b8), 0xb0), 0x560);
    if (!t) return 0;
    const u64 vt = Field<u64>(t, 0);
    return vt == Guest(kEnemyTargetingVt) || vt == Guest(kBaseTargetingVt) ? t : 0;
}

/// Walks the targeting nodes (from +0x18, next at +0x08, at most 64): `fn(node)` for each readable one.
template <class F>
void ForEachTargetNode(u64 targeting, F fn) {
    u64 node = Field<u64>(targeting, 0x18);
    for (int i = 0; node && i < 64; ++i) {
        u8 probe[0x54];
        if (!SafeRead(node, probe, sizeof probe)) return;
        fn(node);
        node = Field<u64>(node, 0x08);
    }
}

void SwapTeams(bool active, bool world_up, const u64 chr_of[kMaxSlots], const bool down[kMaxSlots], int local_slot) {
    if (!world_up) {  // the copies may be freed: forget them without writing
        g_swap.fill(Swap{});
        return;
    }
    for (int i = 0; i < kMaxSlots; ++i) {
        Swap& s = g_swap[i];
        const bool want = active && i != local_slot && down[i] && chr_of[i];
        if (want) {
            if (s.chr != chr_of[i]) {  // a new copy: forget the old pointer without writing
                s.chr = chr_of[i];
                s.team = Field<u32>(s.chr, kChrTeam, 0);
                Log("slot %d body on team %u (was %u)", i, kDownedTeam, s.team);
            }
            if (Field<u32>(s.chr, kChrTeam, kDownedTeam) != kDownedTeam) SafeWrite(s.chr + kChrTeam, &kDownedTeam, 4);
        } else if (s.chr) {
            if (chr_of[i] == s.chr) {  // the copy is still the one in the HUD: safe to write back
                SafeWrite(s.chr + kChrTeam, &s.team, 4);
                Log("slot %d body team back to %u", i, s.team);
            }
            s = Swap{};
        }
    }
}

/// A downed member's copy here must stay hittable: its hit bodies (ChrCtrl +0x20, filter at +0xA8) carry the alive
/// collision layer 8; a body left on another layer (0x36 is a dead chr's) lets strikes pass through it (the same
/// cause as a revived host's "invincible" copy, party_b2 RestoreHitBodies). The game's own setter puts it back.
void KeepHittable(bool active, bool world_up, const u64 chr_of[kMaxSlots], const bool down[kMaxSlots], int local_slot) {
    if (!world_up) return;
    for (int i = 0; i < kMaxSlots; ++i) {
        if (!(active && i != local_slot && down[i] && chr_of[i])) continue;
        const u64 hb = Field<u64>(Field<u64>(chr_of[i], 0x58), 0x20);
        if (!hb) continue;
        const u32 filter = Field<u32>(hb, 0xa8, 0);
        if ((filter & 0x3f) != 0x08)
            reinterpret_cast<void(BB_COOP_SYSV*)(u64, u32)>(Guest(0x1812400))(hb, (filter & ~0x3fu) | 0x08);
    }
}

/// The glow of a downed member's copy here: SpEffect 9026 (the invader's red phantom look: effect row 276, SFX 212), or
/// BB_PARTY_DOWN_REVIVE_FX=<SpEffect id> (0: none; 9036 / 9046 are the other phantom looks). Only on other members'
/// copies (never the local chr: 9026 also cuts max HP 30%, which would shrink the revive's HP), not while an invasion
/// runs (the red would read as the invader), and taken off when the member is up, dead, gone or the rule is off.
constexpr int kDownGlowDefault = 9026;
int GlowEffect() {
    static const int id = [] {
        const char* v = std::getenv("BB_PARTY_DOWN_REVIVE_FX");
        return v && v[0] ? std::atoi(v) : kDownGlowDefault;
    }();
    return id;
}

bool ChrHasSpEffectNode(u64 chr, int id, u64* node_out = nullptr) {
    u64 node = Field<u64>(Field<u64>(chr, 0x1c8), 8);
    for (int guard = 0; node && guard < 256; ++guard, node = Field<u64>(node, 0x58)) {
        if (Field<int>(node, 0x40, -1) == id) {
            if (node_out) *node_out = node;
            return true;
        }
    }
    return false;
}

std::array<u64, kMaxSlots> g_glow_chr{};  // the copy each slot's glow was put on (0: none)

void DownGlow(bool active, bool world_up, const u64 chr_of[kMaxSlots], const bool down[kMaxSlots], int local_slot) {
    const int id = GlowEffect();
    if (!world_up) {  // the copies may be freed: forget them without writing
        g_glow_chr.fill(0);
        return;
    }
    const bool allowed = active && id > 0 && !g_invasion.load();
    for (int i = 0; i < kMaxSlots; ++i) {
        const u64 chr = chr_of[i];
        const bool want = allowed && i != local_slot && down[i] && chr;
        u64& mine = g_glow_chr[i];
        if (want) {
            if (mine && mine != chr) mine = 0;  // a new copy: forget the old pointer without writing
            if (!ChrHasSpEffectNode(chr, id)) {
                u64 vt = 0, fn = 0;
                if (SafeGet(chr, &vt) && vt && SafeGet(vt + 0x3f0, &fn) && fn) {
                    using AddFn = void(BB_COOP_SYSV*)(u64, u64, u64, u64, u64, u64, u64, float, float, float, float, float);
                    reinterpret_cast<AddFn>(fn)(chr, u64(id), chr, 0, 1, 0, 0, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f);
                    if (!mine) Log("slot %d body glow: SpEffect %d on", i, id);
                    mine = chr;
                }
            } else if (!mine) {
                mine = chr;
            }
        } else if (mine) {
            u64 node = 0;
            const u64 list = Field<u64>(mine, 0x1c8);
            if (mine == chr && list && ChrHasSpEffectNode(mine, id, &node)) {
                reinterpret_cast<void(BB_COOP_SYSV*)(u64, u64, u32)>(Guest(0x17e1d90))(list, node, 1);
                Log("slot %d body glow: SpEffect %d off", i, id);
            }
            mine = 0;
        }
    }
}

void LookAway(bool active, const std::vector<u32>& downed, const std::vector<Hunter>& standing) {
    if (!active || (downed.empty() && g_fight_on.empty())) {
        g_fight_on.clear();
        return;
    }
    for (auto& f : g_fight_on) --f.second;
    g_fight_on.erase(std::remove_if(g_fight_on.begin(), g_fight_on.end(), [](const auto& f) { return f.second <= 0; }),
                     g_fight_on.end());
    for (const EnemyKillCandidate& e : balance::LoadedEnemies()) {
        if (!e.chr || !e.alive) continue;
        if (Field<u64>(e.chr, 0x60) != Field<u64>(e.chr, 0x3b8)) continue;  // its AI is replayed from another game
        const u64 targeting = TargetingOf(e.chr);
        if (!targeting) continue;
        const u32 handle = Field<u32>(e.chr, 0x90, 0);
        bool forgot = false;
        int current = 0;  // current character targets left on a standing hunter (memory nodes ignored)
        ForEachTargetNode(targeting, [&](u64 node) {
            const u8 slot = Field<u8>(node, 0x02, 0);
            const std::int32_t kind = Field<std::int32_t>(node, 0x28, 0);
            const u32 target = Field<u32>(node, 0x50, 0);
            if (ForgetsTargetNode(slot, kind, target, downed)) {
                if (Field<float>(node, 0x2c, 0.0f) != kForgottenTimer) SafeWrite(node + 0x2c, &kForgottenTimer, 4);
                forgot = true;
            } else if ((slot & 0x7F) == 1 && kind == 1) {
                ++current;
            }
        });
        if (forgot && handle) {
            const bool known = std::any_of(g_fight_on.begin(), g_fight_on.end(), [&](const auto& f) { return f.first == handle; });
            if (!known) g_fight_on.push_back({handle, kFightOnTicks});
        }
        const auto it = std::find_if(g_fight_on.begin(), g_fight_on.end(), [&](const auto& f) { return f.first == handle; });
        if (it == g_fight_on.end() || forgot || current > 0 || !e.have_pos) continue;
        // forgotten and no current target left: the nearest standing hunter within range
        const Hunter* best = nullptr;
        float best_d = kFightRangeM;
        for (const Hunter& h : standing) {
            const float dx = h.pos[0] - e.pos[0], dy = h.pos[1] - e.pos[1], dz = h.pos[2] - e.pos[2];
            const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (d <= best_d) {
                best_d = d;
                best = &h;
            }
        }
        if (best) {
            reinterpret_cast<void(BB_COOP_SYSV*)(u64, u64, u64, u64, u64)>(Guest(kAddTarget))(
                targeting + 0x10, 0, best->chr, 0, Field<u64>(targeting, 8));
            g_fight_on.erase(it);
        }
    }
}

// ---- The tick's own state ----
struct Member {
    StateMsg msg;
    i64 at_ms = 0;
    bool have = false;
};
struct Event {
    int slot;
    std::string name, body;
};
struct Tk {
    std::array<i64, kMaxSlots> fall_since{};  // a member's down began (0: not down)
    std::array<bool, kMaxSlots> landed{};     // and has reached the lying loop
    Penalty penalty;
    bool have_down = false;
    DownState d;
    bool boss = false;
    i64 last_tick = 0;
    i64 down_since = 0;
    bool flag_at_down = false;  // gsm +0x1522 as the down began: only a rise after it is a death
    bool revive_pending = false;  // a teammate's strike emptied the ring: the next tick ends the down as a revive
    int grace_hp = 0;             // the HP the revive set: the grace keeps it (status damage does not go through the hit handler)
    i64 pose_at = 0;
    i64 pose_try_at = 0;
    i64 circle_since = 0;
    i64 last_send = 0;
    i64 wipe_since = 0;
    i64 grace_until = 0;
    bool getting_up = false;  // controls held and no hits until the get-up animation is over
    bool getup_shown = false;
    i64 getup_shown_at = 0;
    int getup_anim = 0;
    i64 getup_since = 0;
    i64 getup_try_at = 0;
    bool arrival = false;  // a load ended a down: the next live tick tops HP up
    u64 last_player = 0;
    int last_hp = 0;
    std::array<Member, kMaxSlots> members;
};
Tk& T() {
    static Tk t;
    return t;
}
std::mutex g_in_mu;
std::vector<Event> g_in;

struct Published {
    std::array<StateMsg, kMaxSlots> others;
    std::array<bool, kMaxSlots> fresh_down{};
    bool own_down = false;
    float fill[3] = {-1, -1, -1};
    float timer = 1.0f;
    bool timer_on = false;
};
std::mutex g_pub_mu;
Published g_pub;

bool Hooked() {
    static const bool off = [] {
        const char* v = std::getenv("BB_PARTY_DOWN_REVIVE_HOOK");
        return v && v[0] == '0';
    }();
    return !off;
}

u64 DataModule(u64 player) { return Field<u64>(Field<u64>(player, 0x3b0), 0x20); }
int HpOf(u64 dm) { return Field<int>(dm, 0xf8, -1); }
int MaxHpOf(u64 dm) { return Field<int>(dm, 0xfc, 0); }
void SetHp(u64 dm, int hp) { SafeWrite(dm + 0xf8, &hp, 4); }

/// The party's player chrs on this game other than the local one (WorldChrMan +0x30 count, +0x38 entries 0x38 each).
std::vector<u64> OtherPlayerChrs(u64 local) {
    std::vector<u64> out;
    u64 wcm = 0;
    const u64 slot = Guest(kSlotWorldChrMan);
    if (!slot || !SafeGet(slot, &wcm) || !wcm) return out;
    const int n = Field<int>(wcm, 0x30, 0);
    const u64 entries = Field<u64>(wcm, 0x38);
    for (int i = 0; entries && n > 0 && n <= 8 && i < n; ++i) {
        const u64 c = Field<u64>(entries + u64(i) * 0x38, 0);
        if (c && c != local) out.push_back(c);
    }
    return out;
}

/// gsm +0x1522: ChrIns_OnDeath raised "the local player died".
bool GsmDiedFlag() {
    u64 gsm = 0;
    u8 f = 0;
    return SafeGet(Guest(kSlotGsm), &gsm) && gsm && SafeGet(gsm + 0x1522, &f) && f;
}

/// ForcePlayAnimation(10000 = the local player, animation, loop 0, 0) (Lua 2003[18], as party_b2's revive).
void PlayAnimation(int anim) {
    reinterpret_cast<void(BB_COOP_SYSV*)(u32, u32, u32, u32)>(Guest(0x13cbfd0))(10000, u32(anim), 0, 0);
}

/// The chr's animation request gate (the behaviour [+0x3B0]+0x30, byte +0x384) is open.
bool AnimGateOpen(u64 player) {
    const u64 m30 = Field<u64>(Field<u64>(player, 0x3b0), 0x30);
    return m30 && Field<u8>(m30, 0x384) != 0;
}

/// The animation the chr plays now (the newest of its ten-slot history in the animation module), -1 if unreadable.
int CurrentAnim(u64 chr) {
    const u64 ta = Field<u64>(Field<u64>(chr, 0x3b0), 0x18);
    const int idx = Field<int>(ta, 0xc0, -1);
    if (!ta || idx < 0 || idx >= 10) return -1;
    return Field<int>(ta, 0x20 + 0x10 * u64((idx + 9) % 10), -1);
}

/// The game's kill of the local player (what Lua ForceDead does: clear +0x1E3 bit 5, then 0x18BF9A0), HP 0 as the net.
void KillLocal(u64 player, u64 dm) {
    u8 b = 0;
    if (SafeGet(player + 0x1e3, &b)) {
        b = u8(b & 0xdf);
        SafeWrite(player + 0x1e3, &b, 1);
    }
    reinterpret_cast<void(BB_COOP_SYSV*)(u64)>(Guest(0x18bf9a0))(player);
    if (HpOf(dm) > 0) SetHp(dm, 0);
}

void Post(party::PartyLink* link, bool host, const StateMsg& m) {
    if (!link) return;
    link->post_event(host ? party::kBroadcast : party::kHostSlot, kStateEvent, ToJson(m));
}

StateMsg OwnState(const Tk& t, int slot, Phase phase, i64 now) {
    StateMsg m;
    m.slot = slot;
    m.phase = phase;
    if (phase == Phase::Down) {
        m.segments = t.d.segments;
        m.left = static_cast<int>(t.d.left + 0.5);
        m.total = static_cast<int>(t.d.total + 0.5);
        m.timer_ms = t.d.timer_ms;
        m.timer_running = !t.boss && !t.d.timer_held && now - t.d.last_hit_ms >= kRefillDelayMs;
    }
    return m;
}

/// The other members as the wipe rule sees them: connected, not an invader, fresh vitals, their last state.
std::vector<MemberView> OthersView(party::PartyLink* link, const Tk& t, bool host, bool lenient) {
    std::vector<MemberView> out;
    if (!link) return out;
    party::MemberVitals vit[party::kMaxVitals];
    const int nv = link->vitals(vit, party::kMaxVitals);
    const int local = link->local_slot();
    static std::array<i64, kMaxSlots> gone_since{};  // when a member's link was first seen down (0: connected)
    const i64 now_ms = party::hud::NowMs();
    static i64 last_call = 0;  // this runs only while down: a gap since the last call means the times kept are from an earlier down
    if (now_ms - last_call > 2000) gone_since.fill(0);
    last_call = now_ms;
    bool listed[kMaxSlots] = {};
    for (const party::RosterEntry& r : link->roster()) {
        if (r.slot == local) continue;
        const bool tracked = r.slot >= 0 && r.slot < kMaxSlots;
        if (tracked) listed[r.slot] = true;
        if (!r.connected) {  // a link that is reconnecting is no death: standing for a few seconds
            if (tracked && !gone_since[r.slot]) gone_since[r.slot] = now_ms;
            if (tracked && StandingWhileAway(gone_since[r.slot], now_ms) && !(host && link->is_invader(r.slot))) {
                MemberView away;
                away.loading = true;
                out.push_back(away);
            }
            continue;
        }
        if (tracked) gone_since[r.slot] = 0;
        if (host && link->is_invader(r.slot)) continue;
        MemberView m;
        for (int i = 0; i < nv; ++i) {
            if (vit[i].slot != r.slot) continue;
            m.fresh = vit[i].age_ms <= static_cast<std::uint32_t>(kStaleMs) && (vit[i].flags & party::kVitalsValid);
            m.alive = (vit[i].flags & party::kVitalsAlive) != 0;
        }
        if (r.slot >= 0 && r.slot < kMaxSlots) {
            const Member& mem = t.members[r.slot];
            m.downed = mem.have && mem.msg.phase == Phase::Down;
        }
        m.loading = r.state == party::MemberState::Loading || r.state == party::MemberState::Joining;
        if (lenient && !m.fresh) m.loading = true;  // no fresh vitals yet (just joined, a hitch): standing, for a few seconds
        out.push_back(m);
    }
    for (int i = 0; i < kMaxSlots; ++i)
        if (!listed[i]) gone_since[i] = 0;  // a slot the roster dropped: its next return starts fresh
    return out;
}

void Publish(const Tk& t, i64 now) {
    std::lock_guard<std::mutex> lk(g_pub_mu);
    for (int i = 0; i < kMaxSlots; ++i) {
        const Member& m = t.members[i];
        g_pub.fresh_down[i] = m.have && m.msg.phase == Phase::Down && now - m.at_ms <= kStaleMs;
        g_pub.others[i] = m.msg;
    }
    g_pub.own_down = t.have_down;
    for (int i = 0; i < 3; ++i) g_pub.fill[i] = t.have_down ? SegmentFill(t.d, i) : -1.0f;
    g_pub.timer = t.have_down ? TimerFraction(t.d) : 1.0f;
    g_pub.timer_on = t.have_down && !t.boss && !t.d.timer_held && now - t.d.last_hit_ms >= kRefillDelayMs;
}

void ClearPad() {
    runtime_pad_revive_mask(0);
    runtime_pad_revive_hold_move(0);
}

/// The chr's own "takes no hit" bit (damage data +0x1BC bit 1, the one the downed pose sets): on while getting up.
void SetUntouchable(u64 dm, bool on) {
    u32 flags = 0;
    if (!dm || !SafeGet(dm + 0x1bc, &flags)) return;
    const u32 next = on ? flags | 2u : flags & ~2u;
    if (next != flags) SafeWrite(dm + 0x1bc, &next, sizeof next);
}

/// Each tick after a revive: the get-up is asked for until shown, controls stay held and hits are refused until it ends.
void GettingUp(Tk& t, u64 player, u64 dm, bool in_world, bool down_again, i64 now) {
    if (!t.getting_up) return;
    const int cur = in_world ? CurrentAnim(player) : -1;
    const bool showing = cur == t.getup_anim;
    if (showing && !t.getup_shown) {
        t.getup_shown = true;
        t.getup_shown_at = now;
    } else if (!showing && t.getup_shown && now - t.getup_shown_at < kGetUpHeldMs) {
        t.getup_shown = false;  // cut off right away: not the get-up's own end
    }
    const i64 age = now - t.getup_since;
    const bool over = !in_world || down_again || age >= kGetUpMaxMs || (t.getup_shown && !showing) || (!t.getup_shown && age >= kGetUpStartMs);
    if (over) {
        t.getting_up = false;
        if (!down_again) ClearPad();
        SetUntouchable(dm, false);
        t.grace_until = std::max<i64>(t.grace_until, now + kGetUpSafeMs);
        return;
    }
    runtime_pad_revive_mask(0xFFFF & ~kPadOptions);
    runtime_pad_revive_hold_move(1);
    SetUntouchable(dm, true);
    t.grace_until = std::max<i64>(t.grace_until, now + kGetUpSafeMs);
    if (!t.getup_shown && now >= t.getup_try_at && AnimGateOpen(player)) {
        PlayAnimation(t.getup_anim);
        t.getup_try_at = now + kGetUpRetryMs;
    }
}

/// Applies the queued events: states from the others (the host relays a guest's to everyone).
void TakeEvents(Tk& t, party::PartyLink* link, bool host, i64 now) {
    std::vector<Event> in;
    {
        std::lock_guard<std::mutex> lk(g_in_mu);
        in.swap(g_in);
    }
    if (!link) return;
    const int local = link->local_slot();
    for (const Event& e : in) {
        if (e.name == kHitEvent) {  // a teammate's strike on a downed hunter: ours, or the host passes it on
            HitMsg h;
            if (!FromJson(e.body, &h)) continue;
            static std::array<std::array<HitBudget, kMaxSlots>, kMaxSlots> budget{};  // sender x target, host only
            if (host && e.slot >= 0 && e.slot < kMaxSlots &&  // more than two charged colossal swings a second is no swinging
                !HitBudgetAllows(budget[e.slot][h.target], h.amount, now))
                continue;
            if (h.target == local) {
                if (!t.have_down) continue;
                if (ApplyHit(t.d, h.amount, now) == Outcome::Revived) t.revive_pending = true;
                if (EventLogDue()) Log("hit from slot %d for %d, %d/%d left", e.slot, h.amount, static_cast<int>(t.d.left), static_cast<int>(t.d.total));
            } else if (host && h.target != e.slot && h.target < kMaxSlots && t.members[h.target].have &&
                       t.members[h.target].msg.phase == Phase::Down && now - t.members[h.target].at_ms <= kStaleMs) {  // not its own, only a down one
                link->post_event(h.target, kHitEvent, e.body);
            }
            continue;
        }
        StateMsg m;
        if (e.name != kStateEvent || !FromJson(e.body, &m)) continue;
        if (host) m.slot = e.slot;  // never trusted from a guest
        if (m.slot < 0 || m.slot >= kMaxSlots || m.slot == local) continue;
        Member& mem = t.members[m.slot];
        mem.msg = m;
        mem.have = true;
        mem.at_ms = now;
        if (host) link->post_event(party::kBroadcast, kStateEvent, ToJson(m));
    }
}

}  // namespace

void Install() {
    static bool done = false;
    if (done) return;
    done = true;
    if (!Hooked()) {
        std::printf("[coop] feature down_revive: not installed (BB_PARTY_DOWN_REVIVE_HOOK=0)\n");
        Log("feature down_revive: not installed (BB_PARTY_DOWN_REVIVE_HOOK=0)");
        return;
    }
    // original: mov al, r14b; add rsp, 8. load_args: rdi = the data module (rbx), rsi = (return address << 8) | answer.
    if (!HookValueFilter(kNoDeadExit, {0x44, 0x88, 0xF0, 0x48, 0x83, 0xC4, 0x08},
                         {0x48, 0x89, 0xDF, 0x48, 0x8B, 0x75, 0x08, 0x48, 0xC1, 0xE6, 0x08, 0x44, 0x88, 0xF6},
                         &NoDeadFilter, kNoDeadResume, "down_revive IsNoDead filter")) {
        std::printf("[coop] feature down_revive: not installed (IsNoDead exit 0x1a57923 bytes differ)\n");
        Log("feature down_revive: not installed (IsNoDead exit 0x1a57923 bytes differ)");
        return;
    }
    void* gate = nullptr;
    if (ReplacePrologue(kHitGate, {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57}, reinterpret_cast<const void*>(&HitGateWrap), &gate,
                        "down_revive hit gate")) {
        g_gate = reinterpret_cast<GateFn>(gate);
    } else {
        Log("down_revive: hit gate 0x18b79e0 bytes differ: strikes on a downed body may not register");
    }
    if (hiteffects::HitHookInstalled()) {
        hiteffects::SetHitObserver(&HitObserverFn);
    } else {
        Log("no hit hook (hit_effects not installed): revive hits off");
    }
    if (const char* he = std::getenv("BB_HIT_EFFECTS"); he && he[0] == '0')
        Log("down_revive: BB_HIT_EFFECTS=0, so a teammate's lethal blow cannot be told from any other (friendly fire kills go down)");
    std::printf("[coop] feature down_revive: installed (IsNoDead filter)\n");
    Log("feature down_revive: installed (IsNoDead filter at +0x%llx)", static_cast<unsigned long long>(kNoDeadExit));
}

void OnEvent(int from_slot, const std::string& name, const std::string& body) {
    if (name != kStateEvent && name != kHitEvent) return;
    std::lock_guard<std::mutex> lk(g_in_mu);
    int hits = 0;
    for (const Event& e : g_in) hits += e.name == kHitEvent ? 1 : 0;
    if (g_in.size() < 64 && (name != kHitEvent || hits < 32)) g_in.push_back({from_slot, name, body});  // hits never fill the inbox
}

void OnLampRest() { g_lamp_rest.store(true); }

bool LocalDown() { return g_down.load(); }
bool KeepGlowRow(std::uint32_t row) { return row == 276 && g_rule_on.load() && GlowEffect() == kDownGlowDefault; }

int DownedOthers() {
    std::lock_guard<std::mutex> lk(g_pub_mu);
    int n = 0;
    for (bool f : g_pub.fresh_down) n += f ? 1 : 0;
    return n;
}

bool MemberDown(int slot, StateMsg* out) {
    std::lock_guard<std::mutex> lk(g_pub_mu);
    if (slot < 0 || slot >= kMaxSlots || !g_pub.fresh_down[slot]) return false;
    if (out) *out = g_pub.others[slot];
    return true;
}

bool LocalRing(float fill[3], float* timer, bool* timer_on) {
    std::lock_guard<std::mutex> lk(g_pub_mu);
    if (!g_pub.own_down) return false;
    if (fill) std::copy(g_pub.fill, g_pub.fill + 3, fill);
    if (timer) *timer = g_pub.timer;
    if (timer_on) *timer_on = g_pub.timer_on;
    return true;
}

void Tick(const GameSnapshot& s, party::PartyLink* link, bool host) {
    Tk& t = T();
    const i64 now = party::hud::NowMs();
    const int dt = t.last_tick ? static_cast<int>(std::clamp<i64>(now - t.last_tick, 0, 1000)) : 0;
    t.last_tick = now;

    const bool in_world = s.world_up && !s.loading && s.player != 0;
    const bool session = in_world && link && pvp::PartySession(s.session_role, s.cooperators);
    const bool rule = session && party::status::HostRuleOn(party::status::HostRule::DownRevive);
    const u64 dm = in_world ? DataModule(s.player) : 0;

    // What the filter reads at hit time.
    g_rule_on.store(rule);
    g_in_session.store(session);
    g_invasion.store(!invade::InvaderNames().empty() || invade::LocalIsInvader());
    g_friendly_fire.store(party::status::FriendlyFire());
    g_local_data.store(dm);
    {
        std::vector<u64> chrs = in_world ? OtherPlayerChrs(s.player) : std::vector<u64>{};
        std::lock_guard<std::mutex> lk(g_chr_mu);
        g_member_chrs.swap(chrs);
    }
    bool in_void = false;
    float pos[3];
    if (session && balance::ChrPosition(s.player, pos)) {
        const u64 tracker = Field<u64>(s.player, 0x400);
        float safe[3];
        in_void = tracker && SafeRead(tracker + 0x30, safe, 12) && (safe[0] != 0 || safe[1] != 0 || safe[2] != 0) &&
                  pos[1] < safe[1] - kVoidDrop;  // a zero safe spot is no tracker record
    }
    g_in_void.store(in_void);
    GettingUp(t, s.player, dm, in_world, t.have_down || g_down.load(), now);
    g_local_shut.store(in_world && ((t.have_down && t.d.timer_held) || t.getting_up));
    if (g_grace.load() && now >= t.grace_until) g_grace.store(false);
    if (g_dead.load() && (!in_world || HpOf(dm) > 0)) g_dead.store(false);

    TakeEvents(t, link, host, now);
    // A member that left the roster is no longer down.
    if (link) {
        for (int i = 0; i < kMaxSlots; ++i) {
            if (!t.members[i].have) continue;
            bool listed = false;
            for (const party::RosterEntry& r : link->roster()) listed = listed || (r.slot == i && r.connected);
            if (!listed) t.members[i] = Member{};
        }
    } else {
        for (Member& m : t.members) m = Member{};
    }

    // What the hit observer reads: our chr, the members' chrs by slot, who is down, and the R2 / L2 timing.
    g_local_player.store(in_world ? s.player : 0);
    {
        party::hud::Board board;
        party::hud::Read(&board);
        u64 chr_of[kMaxSlots] = {};
        for (int i = 0; i < board.count && i < party::hud::kMaxCompanions; ++i) {
            const party::hud::Companion& c = board.c[i];
            if (c.slot >= 0 && c.slot < kMaxSlots && c.local_read && c.chr) chr_of[c.slot] = c.chr;
        }
        for (int i = 0; i < kMaxSlots; ++i) {
            const Member& m = t.members[i];
            const bool is_down = m.have && m.msg.phase == Phase::Down && now - m.at_ms <= kStaleMs;
            if (!is_down) {
                t.fall_since[i] = 0;
                t.landed[i] = false;
            } else {
                if (!t.fall_since[i]) t.fall_since[i] = now;
                if ((chr_of[i] && CurrentAnim(chr_of[i]) == kAnimDown + 1) || now - t.fall_since[i] >= kLandMaxMs) t.landed[i] = true;
            }
            g_slot_shut[i].store(is_down && !t.landed[i]);
            g_slot_down[i].store(is_down && t.landed[i]);
            g_slot_chr[i].store(chr_of[i]);  // in place: a strike on the hit thread never sees a cleared table
        }
        // Hits land / enemies look away: the downed bodies take team 21, the enemies let go of them.
        bool down[kMaxSlots];  // downed at all
        bool open[kMaxSlots];  // lying: hostile to hits
        std::vector<u32> downed;
        std::vector<Hunter> standing;
        bool fresh[kMaxSlots] = {};  // vitals newer than kStaleMs: a crashed member's leftover copy is never chosen
        if (link) {
            party::MemberVitals vit[party::kMaxVitals];
            const int nv = link->vitals(vit, party::kMaxVitals);
            for (int i = 0; i < nv; ++i)
                if (vit[i].slot >= 0 && vit[i].slot < kMaxSlots)
                    fresh[vit[i].slot] = vit[i].age_ms <= static_cast<u32>(kStaleMs) && (vit[i].flags & party::kVitalsValid);
        }
        for (int i = 0; i < kMaxSlots; ++i) {
            open[i] = g_slot_down[i].load();
            down[i] = open[i] || g_slot_shut[i].load();
            if (down[i] && chr_of[i]) downed.push_back(Field<u32>(chr_of[i], 0x08, 0));
        }
        if (in_world && (t.have_down || g_down.load())) downed.push_back(Field<u32>(s.player, 0x08, 0));
        float lp[3];
        if (in_world && !t.have_down && !g_down.load() && balance::ChrPosition(s.player, lp))
            standing.push_back({s.player, {lp[0], lp[1], lp[2]}});
        for (int i = 0; i < board.count && i < party::hud::kMaxCompanions; ++i) {
            const party::hud::Companion& c = board.c[i];
            if (c.slot >= 0 && c.slot < kMaxSlots && c.local_read && c.chr && c.have_pos && c.alive && c.hp > 0 &&
                !down[c.slot] && c.connected && fresh[c.slot])
                standing.push_back({c.chr, {c.pos[0], c.pos[1], c.pos[2]}});
        }
        downed.erase(std::remove(downed.begin(), downed.end(), 0u), downed.end());
        SwapTeams(rule, in_world, chr_of, open, link ? link->local_slot() : -1);
        KeepHittable(rule, in_world, chr_of, open, link ? link->local_slot() : -1);
        DownGlow(rule, in_world, chr_of, down, link ? link->local_slot() : -1);
        LookAway(rule, downed, standing);
    }
    {
        static bool r2_was = false;
        static i64 r2_press = 0;
        const u32 pad = runtime_pad_raw_buttons();
        const bool r2 = (pad & 0x200) != 0;
        if (r2 && !r2_was) r2_press = now;
        if (!r2 && r2_was) {
            g_r2_release.store(now);
            g_r2_hold.store(static_cast<int>(std::min<i64>(now - r2_press, 100000)));
        }
        r2_was = r2;
        if (pad & 0x100) g_l2_last.store(now);
    }

    const int hp = in_world ? HpOf(dm) : -1;
    const int max_hp = in_world ? MaxHpOf(dm) : 0;

    // A full death of the local hunter (alive -> dead on the same live player, never a read of 0 during a load).
    if (in_world && s.player == t.last_player && t.last_hp > 0 && hp == 0 && max_hp > 1 && !t.have_down && !g_down.load()) {
        t.penalty.Rest();
        Log("death, penalty reset");
    }
    t.last_player = in_world ? s.player : 0;
    t.last_hp = in_world ? hp : 0;

    if (g_grace.load() && dm && hp < t.grace_hp) SetHp(dm, t.grace_hp);  // the grace holds HP too, not only the life
    // Arrival after a load that ended a down: never stand up at 1 HP.
    if (t.arrival && in_world && hp > 0 && max_hp > 0) {
        if (hp < RevivedHp(max_hp)) SetHp(dm, RevivedHp(max_hp));
        t.penalty.Up(now);
        t.arrival = false;
    }

    // The penalty: a lamp rest or the Hunter's Dream resets it; standing time decays it.
    if (g_lamp_rest.exchange(false) || (in_world && InHuntersDream(s.map_id))) t.penalty.Rest();
    if (in_world && !t.have_down && !g_down.load() && hp > 0) t.penalty.Tick(now);

    // BB_PARTY_DOWN_REVIVE_TEST=<s>[:<n>[:b]] (only with BB_HEADLESS=1): for the co-op scenarios, this hunter takes one lethal hit s seconds after n
    // players (this one included; default 1) are alive in the session: HP 0, then the game's IsNoDead question as a hit
    // damage check asks it (the test director's kills never reach IsNoDead). With the rule on the hunter goes down; off,
    // the game's own death follows.
    static int test_s = 0, test_n = 1;
    static char test_boss = 0;  // "<s>:<n>:b": the clock starts once a boss bar is up
    static const bool testing = [] {
        const char* v = std::getenv("BB_PARTY_DOWN_REVIVE_TEST");
        const char* headless = std::getenv("BB_HEADLESS");  // the QA runs set it; a stray variable in a played session does nothing
        return headless && headless[0] == '1' && v && std::sscanf(v, "%d:%d:%c", &test_s, &test_n, &test_boss) >= 1 && test_s > 0;
    }();
    static i64 test_at = 0;
    if (testing && t.have_down) test_at = -1;  // a real down came first: the aid has done its job
    if (testing && test_at >= 0 && session && in_world && hp > 0 && !t.have_down) {
        int alive = 1;
        if (!test_at) {
            for (const MemberView& m : OthersView(link, t, host, false)) alive += m.fresh && m.alive;
            if (alive >= test_n && (test_boss != 'b' || b2::BossBarLine(nullptr))) test_at = now + test_s * 1000;
        }
        if (test_at && now >= test_at) {
            test_at = -1;
            SetHp(dm, 0);
            const bool kept = NoDeadFilter(dm, (static_cast<u64>(Guest(0x01A2BF7D)) << 8) | 0) != 0;
            if (kept) SetHp(dm, 1);
            Log("test: lethal hit: %s", kept ? "down" : "death");
        }
    }

    // The filter set the down: build it.
    if (g_down.load() && !t.have_down) {
        if (!in_world || hp < 0) {
            g_down.store(false);
        } else {
            t.d = BeginDown(t.penalty.value, g_down_at_ms.load());
            t.penalty.Down();
            t.have_down = true;
            t.down_since = now;
            t.revive_pending = false;
            t.flag_at_down = GsmDiedFlag();
            t.pose_at = now + kPoseDelayMs;
            t.pose_try_at = 0;
            t.d.timer_held = true;  // starts once the hunter lies (the held loop shows)
            t.circle_since = 0;
            t.last_send = 0;
            t.wipe_since = 0;
            runtime_pad_revive_mask(0xFFFF & ~kPadOptions);  // every button except Options
            runtime_pad_revive_hold_move(1);                  // no walking out of the pose; the camera still moves
            Log("down: %d segment(s), %d, penalty now %d", t.d.segments, static_cast<int>(t.d.total), t.penalty.value);
        }
    }

    if (t.have_down) {
        // The game killed the hunter during the down (void, scripted kill): ChrIns_OnDeath raised gsm +0x1522. No HP hold then.
        const bool died = in_world && !t.flag_at_down && GsmDiedFlag();
        if (in_world && !died && hp <= 0) SetHp(dm, 1);  // the held check leaves 1 HP; a stray tick must not
        t.boss = b2::BossBarLine(nullptr);
        if (t.d.timer_held && ((in_world && CurrentAnim(s.player) == kAnimDown + 1) || now - t.down_since >= kLandMaxMs)) {
            t.d.timer_held = false;
        }
        Outcome outcome = Tick(t.d, now, dt, t.boss);
        if (t.revive_pending) outcome = Outcome::Revived;
        const u32 raw = runtime_pad_raw_buttons();
        if (raw & kPadCircle) {
            if (!t.circle_since) t.circle_since = now;
        } else {
            t.circle_since = 0;
        }
        const int held_ms = t.circle_since ? static_cast<int>(now - t.circle_since) : 0;
        const std::vector<MemberView> others = OthersView(link, t, host, now - t.down_since < 5000);
        DownEnd end = NextEnd(outcome, rule, !in_world || !session, (session || !in_world) && !others.empty() && Wiped(others), held_ms);  // a lost session ends the down quietly, as a load does; no member listed (a link reconnecting) is no wipe
        if (died && end != DownEnd::Load) end = DownEnd::Timer;  // already dead: end the down as a death, nothing left to kill

        if (end == DownEnd::Wipe && host) {  // one load for everyone: wait until the guests are counted dead
            int members = 0, down = 0;
            if (b2::HostPartyDown(&members, &down)) {
                if (!t.wipe_since) t.wipe_since = now;
                if (!HostWipeKillNow(members <= 0 ? static_cast<int>(others.size()) : members, down, now - t.wipe_since)) {
                    end = DownEnd::None;
                } else if (down < members) {
                    Log("wipe, host kills without every guest counted (%d of %d)", down, members);
                }
            }
        }

        if (end == DownEnd::None) {
            // The pose is asked for again until the game shows it: a request is dropped while the chr takes none
            // (the lethal hit's own reaction), and a later hit reaction can break it.
            if (now >= t.pose_at && now >= t.pose_try_at && in_world) {
                const int cur = CurrentAnim(s.player);
                if (cur != kAnimDown && cur != kAnimDown + 1 && AnimGateOpen(s.player)) {
                    PlayAnimation(kAnimDown);
                    t.pose_try_at = now + kPoseRetryMs;
                }
            }
            if (now - t.last_send >= kStateResendMs) {
                t.last_send = now;
                Post(link, host, OwnState(t, link ? link->local_slot() : -1, Phase::Down, now));
            }
        } else {
            const int slot = link ? link->local_slot() : -1;
            t.have_down = false;
            g_down.store(false);
            ClearPad();
            switch (end) {
            case DownEnd::Revived:
                if (in_world && max_hp > 0) SetHp(dm, RevivedHp(max_hp));
                t.grace_hp = max_hp > 0 ? RevivedHp(max_hp) : 1;
                t.getup_anim = in_world ? kAnimGetUp : 0;
                if (t.getup_anim > 0) {
                    t.getting_up = true;
                    t.getup_shown = false;
                    t.getup_since = now;
                    t.getup_try_at = now + kGetUpDelayMs;
                }
                g_grace.store(true);
                t.grace_until = now + kGraceMs;
                t.penalty.Up(now);
                Post(link, host, OwnState(t, slot, Phase::Up, now));
                Log("revived");
                break;
            case DownEnd::Load:  // a loading screen is not a death: the chr is being unloaded, nothing to kill
                t.arrival = true;
                Post(link, host, OwnState(t, slot, Phase::Up, now));
                Log("load while down, down ended");
                break;
            default:  // GiveUp, Timer, Wipe, RuleOff: a real death
                g_dead.store(true);
                if (in_world && !died) KillLocal(s.player, dm);
                t.penalty.Rest();
                Post(link, host, OwnState(t, slot, Phase::Dead, now));
                Log("down ended in death (%s)", died ? "died during the down" : end == DownEnd::GiveUp ? "gave up"
                                                : end == DownEnd::Timer ? "timer"
                                                : end == DownEnd::Wipe  ? "wipe"
                                                                        : "rule off");
                break;
            }
        }
    } else if (g_down.load() == false) {
        t.wipe_since = 0;
    }
    Publish(t, now);
}

}  // namespace coop::revive
