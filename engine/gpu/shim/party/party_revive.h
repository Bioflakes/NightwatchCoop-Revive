// SPDX-License-Identifier: GPL-3.0-or-later
// Down and revive, the game side (the decisions are party_revive_rules.h; spec
// engine/docs/party/down_revive.md). With the host's rule on, a killing blow
// puts the local hunter down at 1 HP (the game's IsNoDead answer is held), lying on the ground; a ring of segments
// drains with teammates' strikes (Task 6) and the down ends in a revive, or in the game's own death.
// Env: BB_PARTY_DOWN_REVIVE_HOOK=0 never installs the hook.
#pragma once

#include "game_state.h"
#include "party_revive_rules.h"

#include <cstdint>
#include <string>

namespace party {
class PartyLink;
}

namespace coop::revive {

/// bbgpu_patch_image, with the other hooks (before MarkImageHooksDone). The IsNoDead filter at its one exit
/// 0x01A57923; logs "feature down_revive: installed" or "feature down_revive: not installed (why)".
void Install();

/// The director's tick (main thread, party mode only). `host`: this game hosts the party.
void Tick(const GameSnapshot& s, party::PartyLink* link, bool host);

/// The link's callback thread: a member's `revive_state` / `revive_hit` event. Only queued; Tick applies it.
void OnEvent(int from_slot, const std::string& name, const std::string& body);

/// Any thread: a lamp rest or lamp menu (party_balance); the tick resets the down count.
void OnLampRest();

/// Any thread: the phantom glow row (SpEffectVfxParam) `row` keeps its SFX with the "companions without glow" setting on:
/// 276, the red glow of a downed member's copy, while the rule is on.
bool KeepGlowRow(std::uint32_t row);

/// Any thread: the local hunter is down.
bool LocalDown();
/// Others' fresh "down" states (never the local hunter). From the tick's snapshot.
int DownedOthers();
/// A fresh "down" state of member `slot` (never the local hunter). `out` may be nullptr.
bool MemberDown(int slot, StateMsg* out);
/// The local ring: three fills (-1 = no segment), the timer fraction and whether it runs. False when not down.
bool LocalRing(float fill[3], float* timer, bool* timer_on);

}  // namespace coop::revive
