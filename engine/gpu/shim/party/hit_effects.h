// SPDX-License-Identifier: GPL-3.0-or-later
// hit_effects (Nightwatch 0.3.0 feature, visual): mods replace the engine's elemental hit overlay (Bolt 880 / 10880 /
// 10980, fire 800 / 806 families) while the ATTACKER has a SpEffect on. docs/modding/hit_effects.md.
#pragma once

#include <cstdint>

namespace coop::hiteffects {

/// bbgpu_patch_image, every mode, before MarkImageHooksDone. Off with BB_HIT_EFFECTS=0. Logs
/// "feature hit_effects: installed (...)" or "feature hit_effects: not installed (why)".
void Install();

/// The attacker chr of the hit the game is handling on this thread (0 outside a hit, or when the hook is not
/// installed). Set for the length of the hit handler 0x1A2A770; down and revive reads it in its IsNoDead filter.
std::uint64_t CurrentAttacker();

/// One observer of every hit, called just before (`after` false) and just after (`after` true) the game's hit handler,
/// on the thread that handles the hit: `damage_module` (the defender's, its chr at +8), the attacker chr, the hit record.
/// Down and revive uses it. Nothing is called while the hook is not installed.
using HitObserver = void (*)(std::uint64_t damage_module, std::uint64_t attacker, std::uint64_t record, bool after);
void SetHitObserver(HitObserver fn);
/// The hit hook is installed (the observer will be called).
bool HitHookInstalled();

}  // namespace coop::hiteffects
