// SPDX-License-Identifier: GPL-3.0-or-later
// Down and revive (Nightreign style, a host party rule): the decisions. Pure logic, no game access
// (unit test: tests/test_party_revive_rules.cpp); the game side is party_revive.cpp.
//
// A killing blow puts the hunter down at 1 HP. Teammates strike the body to revive it: a ring of 1 to
// 3 segments (more after each down, back down over time standing) drains with each strike and refills
// when nobody strikes. A 15 s timer outside boss fights, holding Circle, a wipe (nobody standing) or
// the rule switched off end the down in a real death. Spec:
// engine/docs/party/down_revive.md.
#pragma once

#include "../net/json.h"

#include <algorithm>
#include <cstdint>
#include <exception>
#include <string>
#include <vector>

namespace coop::revive {

// The numbers (engine/docs/party/down_revive.md).
inline constexpr int kSegmentHp[3] = {40, 45, 80};    // revive HP per segment, by segment count
inline constexpr int kRefillPerSec[3] = {2, 9, 40};   // refill per second, by segment count
inline constexpr int kTimerMs = 15000;                // the down timer (outside boss fights)
inline constexpr int kRefillDelayMs = 3500;           // no refill and no timer this long after a hit
inline constexpr int kRevivePercent = 50;             // HP after a revive, % of max
inline constexpr int kGraceMs = 2000;                 // no damage this long after a revive
inline constexpr std::int64_t kDecayMs = 180000;      // the penalty drops by 1 per this much standing
inline constexpr int kGiveUpMs = 2000;                // hold Circle this long to give up
inline constexpr int kStateResendMs = 250;            // a downed hunter's state, resent
inline constexpr int kStaleMs = 3000;                 // a member's state older than this is stale
inline constexpr std::int64_t kWipeKillWaitMs = 3000; // the host's wipe kill waits at most this long
inline constexpr int kMaxSlots = 8;                   // party slots a peer's message may name (0..7)
inline constexpr int kMaxHitPerSecond = 100;          // what one sender may add to one target a second (two charged colossal swings)
inline constexpr int kReconnectGraceMs = 5000;        // a member whose link is down this long still counts as standing
inline constexpr int kMaxHitAmount = 50;              // the most one hit can do: colossal 25, charged x2
inline constexpr int kMaxTotal = 240;                 // the largest ring: 3 segments of 80

inline constexpr const char* kStateEvent = "revive_state";
inline constexpr const char* kHitEvent = "revive_hit";

enum class Phase : int { Up, Down, Dead };
enum class WeaponClass : int { Light, Medium, Heavy, Colossal, Gun };
enum class Attack : int { Normal, Heavy, Charged };

/// Revive damage of one hit: fixed per weapon class and attack (upgrades don't count). Integer math,
/// rounded down: 10 * 1.3 in floating point floors to 12.
inline int ReviveDamage(WeaponClass c, Attack a) {
    int base = 15;
    switch (c) {
    case WeaponClass::Light: base = 10; break;
    case WeaponClass::Medium: base = 15; break;
    case WeaponClass::Heavy: base = 20; break;
    case WeaponClass::Colossal: base = 25; break;
    case WeaponClass::Gun: base = 5; break;
    }
    const int pct = a == Attack::Charged ? 200 : a == Attack::Heavy ? 130 : 100;
    return base * pct / 100;
}

/// The weapon class of a weapon's motion category (EquipParamWeapon wepmotionCategory, byte +0xE3).
/// Numbers from vanilla 1.09 (tools/revive/dump_weapon_categories.py). Mod weapons such as Nocturne's
/// reuse vanilla categories. Any category not listed counts as Medium. 42 is both Bare Fists and Kos
/// Parasite: one category, one class; the author chose Light for both.
inline WeaponClass ClassForCategory(int wepmotion_category) {
    switch (wepmotion_category) {
    case 27:   // Blade of Mercy
    case 40:   // Reiterpallasch
    case 42:   // Bare Fists, Kos Parasite
    case 47:   // Beast Claw
    case 127:  // Threaded Cane
    case 144:  // Rakuyo
    case 149:  // Simon's Bowblade
        return WeaponClass::Light;
    case 30:   // Hunter Axe
    case 37:   // Burial Blade
    case 141:  // Beast Cutter
    case 143:  // Holy Moonlight Sword
    case 145:  // Boom Hammer
    case 146:  // Bloodletter
        return WeaponClass::Heavy;
    case 34:   // Ludwig's Holy Blade
    case 35:   // Logarius' Wheel
    case 48:   // Kirkhammer
    case 142:  // Amygdalan Arm
    case 148:  // Whirligig Saw
        return WeaponClass::Colossal;
    case 24:   // Hunter Pistol
    case 31:   // Cannon
    case 39:   // Rosmarinus
    case 41:   // Hunter Blunderbuss
    case 128:  // Evelyn
    case 129:  // Repeating Pistol
    case 130:  // Ludwig's Rifle
    case 132:  // Flamesprayer
    case 150:  // Gatling Gun
    case 152:  // Church Cannon
    case 153:  // Piercing Rifle
        return WeaponClass::Gun;
    default:   // Saw Cleaver 28, Saw Spear 38, Beasthunter Saif 140, Chikage 29, Tonitrus 33, Stake Driver 22,
               // Church Pick 147, Rifle Spear 36, Fist of Gratia 151,
               // torches 25, shields 20, and everything unknown
        return WeaponClass::Medium;
    }
}

struct DownState {
    int segments = 0;
    double total = 0, left = 0;
    int timer_ms = kTimerMs;
    std::int64_t last_hit_ms = 0;
    bool timer_held = false;  // the hunter is still falling: the down timer waits
};

/// A new down. `penalty` is the hunter's penalty before this down: 0 → 1 segment, at most 3. No hit
/// yet, so the timer runs from the start.
inline DownState BeginDown(int penalty, std::int64_t now_ms) {
    DownState s;
    s.segments = std::clamp(penalty + 1, 1, 3);
    s.total = s.left = static_cast<double>(s.segments) * kSegmentHp[s.segments - 1];
    s.last_hit_ms = now_ms - kRefillDelayMs;
    return s;
}

/// The attack a hit belongs to, from the last R2 release: a heavy swing lands after the button is let go. A release
/// within 1200 ms of the hit counts (held 600 ms or more: a charged swing); none recent: a normal attack. A heuristic: a
/// light swing within 1200 ms of an unrelated R2 release counts as heavy (a known limit, down_revive.md).
/// `last_release` 0 = no release seen.
inline Attack AttackFromR2(std::int64_t now_ms, std::int64_t last_release, int hold_ms) {
    if (last_release <= 0 || now_ms - last_release > 1200) return Attack::Normal;
    return hold_ms >= 600 ? Attack::Charged : Attack::Heavy;
}

enum class Outcome : int { StillDown, Revived, TimerDeath };

/// A revive hit: `left` never goes below 0, and any hit once it is 0 (a late one) is still a revive.
inline Outcome ApplyHit(DownState& s, int amount, std::int64_t now_ms) {
    if (amount <= 0) {  // not a hit: it must not pause the refill and the timer
        return s.left <= 0 ? Outcome::Revived : Outcome::StillDown;
    }
    s.left = std::max(0.0, s.left - std::max(0, amount));
    s.last_hit_ms = now_ms;
    return s.left <= 0 ? Outcome::Revived : Outcome::StillDown;
}

/// Time passes while down. Within kRefillDelayMs of the last hit nothing moves; after that the ring
/// refills and, outside a boss fight, the timer runs.
inline Outcome Tick(DownState& s, std::int64_t now_ms, int dt_ms, bool boss_fight) {
    if (now_ms - s.last_hit_ms < kRefillDelayMs) {
        return Outcome::StillDown;
    }
    const int seg = std::clamp(s.segments, 1, 3);
    s.left = std::min(s.total, s.left + kRefillPerSec[seg - 1] * dt_ms / 1000.0);
    if (!boss_fight && !s.timer_held) {
        s.timer_ms -= dt_ms;
        if (s.timer_ms <= 0) {
            s.timer_ms = 0;
            return Outcome::TimerDeath;
        }
    }
    return Outcome::StillDown;
}

/// Segment `i` (0..2) of the ring: -1 for a segment beyond `segments` (drawn empty, grey), else its fill
/// 0..1. The last segment drains first.
inline float SegmentFill(const DownState& s, int i) {
    if (i < 0 || i >= s.segments || s.segments <= 0 || s.total <= 0) {
        return -1.0f;
    }
    const double per = s.total / s.segments;
    return static_cast<float>(std::clamp((s.left - i * per) / per, 0.0, 1.0));
}

inline float TimerFraction(const DownState& s) {
    return std::clamp(static_cast<float>(s.timer_ms) / kTimerMs, 0.0f, 1.0f);
}

inline int RevivedHp(int max_hp) {
    return std::max(1, max_hp * kRevivePercent / 100);
}

/// The hunter's down count: each down adds a segment to the next one (at most 3); it drops by 1 per
/// kDecayMs standing (time down never counts) and goes back to 0 at a lamp, in the Hunter's Dream or
/// at a full death.
struct Penalty {
    int value = 0;
    std::int64_t since_ms = 0;

    void Down() { value = std::min(value + 1, 3); }
    /// Standing again (revived, or arrived after a load): the decay count starts now.
    void Up(std::int64_t now) { since_ms = now; }
    /// Called only while standing.
    void Tick(std::int64_t now) {
        if (value <= 0) {
            since_ms = now;  // nothing to decay: no time is banked
            return;
        }
        while (value > 0 && now - since_ms >= kDecayMs) {
            --value;
            since_ms += kDecayMs;
        }
    }
    void Rest() { value = 0; }
};

enum class LethalCheck : int { Other, Lethal, Instant, AfterHit };

/// The game's IsNoDead callers (the address after each `call IsNoDead`, 1.09 eboot, ours), from
/// Yharnam Together's table (bloodborne_party.cpp:5506).
inline LethalCheck ClassifyCaller(std::uint64_t return_offset) {
    switch (return_offset) {
    case 0x01A2BF7D: return LethalCheck::Lethal;    // hit damage
    case 0x01A2C05F: return LethalCheck::AfterHit;  // the check after every hit
    case 0x01A2FB4A:                                // status effects: poison, frenzy and the like
    case 0x01A2FBE6:
    case 0x01A2FDD4: return LethalCheck::Lethal;
    case 0x01A35E10:                                // fall damage, and its check afterwards
    case 0x01A35E7E: return LethalCheck::Lethal;
    case 0x018BF9EE:                                // the game's kills
    case 0x018BF86C:
    case 0x018CE5EE: return LethalCheck::Instant;
    case 0x018BCD9C:                                // HP set outright
    case 0x018BC5C5: return LethalCheck::Instant;
    default: return LethalCheck::Other;
    }
}

/// A lethal check while the character falls off the world stays a real death.
inline LethalCheck InVoid(LethalCheck c, bool in_void) {
    return c == LethalCheck::Lethal && in_void ? LethalCheck::Instant : c;
}

/// IsNoDead's answer for the local hunter: the game's own, or "no dead" for a lethal check when the
/// hunter may go down or is down already (it stays at 1 HP).
inline bool KeepAlive(LethalCheck c, int hp, bool may_go_down, bool down, bool game_answer, bool in_void) {
    if (c == LethalCheck::AfterHit) {
        c = hp <= 0 ? LethalCheck::Lethal : LethalCheck::Other;
    }
    c = InVoid(c, in_void);  // after AfterHit is resolved: a lethal hit in the void stays a real death
    return game_answer || (c == LethalCheck::Lethal && (may_go_down || down));
}

inline bool MayGoDown(bool rule_on, bool in_session, bool invasion, bool friendly_fire_kill) {
    return rule_on && in_session && !invasion && !friendly_fire_kill;
}

/// A teammate's kill with friendly fire on stays a real death.
inline bool TeammateKill(bool friendly_fire_rule, std::uint64_t attacker,
                         const std::vector<std::uint64_t>& member_chrs) {
    return friendly_fire_rule && attacker != 0 &&
           std::find(member_chrs.begin(), member_chrs.end(), attacker) != member_chrs.end();
}

struct MemberView {
    bool fresh = false;    ///< vitals newer than kStaleMs
    bool alive = false;    ///< HP > 0
    bool downed = false;   ///< its last revive state is Down
    bool loading = false;  ///< connected and in a loading screen (roster Loading / Joining)
};

/// A teammate in a loading screen sends no vitals but still counts as standing.
inline bool Standing(const MemberView& m) {
    return !m.downed && ((m.fresh && m.alive) || m.loading);
}

/// Nobody else is standing (an empty list is a wipe).
inline bool Wiped(const std::vector<MemberView>& others) {
    return std::none_of(others.begin(), others.end(), [](const MemberView& m) { return Standing(m); });
}

/// The host's own kill on a wipe waits until every other member is counted dead, at most
/// kWipeKillWaitMs (a guest whose vitals are stale).
inline bool HostWipeKillNow(int others, int others_dead, std::int64_t waited_ms) {
    return others_dead >= others || waited_ms >= kWipeKillWaitMs;
}

/// What one sender may add to one target's ring: at most kMaxHitPerSecond revive HP in any second (a window that starts
/// with its first hit). False: this hit is dropped.
struct HitBudget {
    std::int64_t since_ms = 0;
    int sum = 0;
};
inline bool HitBudgetAllows(HitBudget& b, int amount, std::int64_t now_ms) {
    if (now_ms - b.since_ms >= 1000) b = HitBudget{now_ms, 0};
    if (b.sum + amount > kMaxHitPerSecond) return false;
    b.sum += amount;
    return true;
}

/// A member whose link is down since `gone_ms` (0: not down) still counts as standing for kReconnectGraceMs.
inline bool StandingWhileAway(std::int64_t gone_ms, std::int64_t now_ms) {
    return gone_ms > 0 && now_ms - gone_ms < kReconnectGraceMs;
}

enum class DownEnd : int { None, GiveUp, Timer, Wipe, RuleOff, Load, Revived };

/// How the down ends this tick, if it does. A wipe first (also when its respawn load has begun), but a
/// hunter whose ring just drained is standing; then a loading screen (a quiet end), the rule switched
/// off, the revive, the timer, and Circle held.
inline DownEnd NextEnd(Outcome o, bool rule_on, bool loading, bool wiped, int circle_held_ms) {
    if (wiped && o != Outcome::Revived) return DownEnd::Wipe;
    if (loading) return DownEnd::Load;
    if (!rule_on) return DownEnd::RuleOff;
    if (o == Outcome::Revived) return DownEnd::Revived;
    if (o == Outcome::TimerDeath) return DownEnd::Timer;
    if (circle_held_ms >= kGiveUpMs) return DownEnd::GiveUp;
    return DownEnd::None;
}

/// One other member as the host's wipe count sees it (the local hunter is never listed: MemberTaskCount counts guests).
struct MemberDownView {
    int slot = -1;
    bool hp0 = false;    ///< its own fresh vitals say HP 0 (a real death)
    bool downed = false; ///< its last revive state is a fresh Down
};

/// Members seen down: each counted once if `hp0 || downed`, so a guest whose down just ended in death (HP 0 and a
/// still-fresh down state) counts once.
inline int SeenDownWithRevive(const std::vector<MemberDownView>& others) {
    int n = 0;
    for (const MemberDownView& m : others) n += (m.hp0 || m.downed) ? 1 : 0;
    return n;
}

/// A targeting node (the enemy AI's list of what it fights) the enemy lets go of: a current character target
/// (slot type 1, bit 7 ignored; kind 1) on a downed hunter's handle. Memory nodes (slot type 7) stay.
inline bool ForgetsTargetNode(std::uint8_t slot, std::int32_t kind, std::uint32_t handle,
                              const std::vector<std::uint32_t>& downed) {
    return (slot & 0x7F) == 1 && kind == 1 &&
           std::find(downed.begin(), downed.end(), handle) != downed.end();
}

// The party events.
struct StateMsg {
    int slot = -1;
    Phase phase = Phase::Up;
    int segments = 0;
    int left = 0;
    int total = 0;
    int timer_ms = 0;
    bool timer_running = false;
};
struct HitMsg {
    int target = -1;
    int amount = 0;
};

inline std::string ToJson(const StateMsg& m) {
    json::Value v = json::Value::make_object();
    v.set("slot", m.slot);
    v.set("phase", static_cast<int>(m.phase));
    v.set("segments", m.segments);
    v.set("left", m.left);
    v.set("total", m.total);
    v.set("timer_ms", m.timer_ms);
    v.set("timer_running", m.timer_running);
    return json::dump(v, 0);
}

inline std::string ToJson(const HitMsg& m) {
    json::Value v = json::Value::make_object();
    v.set("target", m.target);
    v.set("amount", m.amount);
    return json::dump(v, 0);
}

namespace detail {
/// Peer input: a small JSON object, or nothing.
inline bool ParseObject(const std::string& text, json::Value& v) {
    std::string err;
    return text.size() <= 1024 && json::parse(text, v, err) && v.type == json::Value::Type::Object;
}
/// A peer's number as an int: NaN is 0, anything out of range is clamped (a bare cast would be undefined).
inline int Int(const json::Value& v, const char* key) {
    const double d = json::num(v, key);
    if (d != d) return 0;
    return static_cast<int>(std::clamp(d, -2147483648.0, 2147483647.0));
}
}  // namespace detail

inline bool FromJson(const std::string& text, StateMsg* out) {
    json::Value v;
    if (!out || !detail::ParseObject(text, v)) {
        return false;
    }
    try {
        StateMsg m;
        m.slot = detail::Int(v, "slot");
        if (m.slot < 0 || m.slot >= kMaxSlots) {
            return false;
        }
        const int phase = detail::Int(v, "phase");
        if (phase < 0 || phase > static_cast<int>(Phase::Dead)) {
            return false;
        }
        m.phase = static_cast<Phase>(phase);
        m.segments = std::clamp(detail::Int(v, "segments"), 0, 3);
        m.total = std::clamp(detail::Int(v, "total"), 0, kMaxTotal);
        m.left = std::clamp(detail::Int(v, "left"), 0, m.total);
        m.timer_ms = std::clamp(detail::Int(v, "timer_ms"), 0, kTimerMs);
        m.timer_running = json::flag(v, "timer_running");
        *out = m;
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

inline bool FromJson(const std::string& text, HitMsg* out) {
    json::Value v;
    if (!out || !detail::ParseObject(text, v)) {
        return false;
    }
    try {
        HitMsg m;
        m.target = detail::Int(v, "target");
        m.amount = detail::Int(v, "amount");
        if (m.target < 0 || m.target >= kMaxSlots || m.amount < 1 || m.amount > kMaxHitAmount) {
            return false;
        }
        *out = m;
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

}  // namespace coop::revive
