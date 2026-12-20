# Down and revive (Nightreign style)

A party member who takes a killing blow goes down instead of dying: they lie at 1 HP and teammates strike the body to
bring them back, with a ring over the body showing how close the revive is. It works the way Elden Ring Nightreign's
does, adapted to Bloodborne. Yharnam Together has a similar feature ("Going down"), but its pose never played and it
gave little feedback; this one is built into the engine, because a plain mod can't catch the killing blow, share the
downed state across the party or draw a HUD element. A **host rule, off by default**.

Code: `gpu/shim/party/party_revive.cpp` (game side), `party_revive_rules.h` (pure: the state machine, the numbers, the
weapon classes, the wipe decision; unit test `party-revive-rules-test`, `tests/test_party_revive_rules.cpp`), the ring in
`party_hud.cpp` / `seamless_overlay.cpp` (test `party-hud-test`), the rule in `coop::balance::Rules::down_revive`
(`party_balance_rules.h`, JSON key `down_revive`), the in-game row in `bbport_game_menu_pages.cpp`, the launcher toggle in
`launcher/windows/BloodborneLauncher/Views/PlayPage.cs`.

## Switches

| Where | What |
|---|---|
| bbport.ini `party_down_revive=1` / env `BB_PARTY_DOWN_REVIVE=0/1` (wins over the ini) | the host's rule (live, off by default). Guests follow the host's value; a host from before it sends none: off |
| System > Party Settings > Party rules: Rot > **Down and revive** | the game's row (the host's; the page's help line names it) |
| Launcher Play > Rules > **Death and revival** | the same, host only |
| env `BB_PARTY_DOWN_REVIVE_HOOK=0` | the IsNoDead filter is never installed (a test aid) |
| env `BB_PARTY_DOWN_REVIVE_LOG=1` | per-event lines (each strike, the grace guard), at most 10 a second |
| env `BB_PARTY_DOWN_REVIVE_FX=<id>` | the SpEffect glowing on a downed member's copy (default 9026, red; 0 none; 9036 / 9046 other phantom looks); not on the local chr, not during an invasion |
| env `BB_PARTY_DOWN_REVIVE_TEST=<s>[:<n>[:b]]` | a test aid for the co-op scenarios (off unless set, and only with `BB_HEADLESS=1`): this hunter takes one lethal hit (once, and not after a real down) s seconds after n players are alive in the session (with `:b`, and a boss bar is up) |

Always logged (`Party: revive:`): the install line (`feature down_revive: installed` / `not installed (...)`), each state
change (down, revived, death with its reason, load end) and a team swap (`slot N body on team 21 (was T)`).

## What happens

- **Down.** A lethal check on the local hunter is held (IsNoDead's answer becomes "not dead"); the tick builds the
  down: 1 segment of the revive ring the first time, 2 and 3 for the next downs (`Penalty`: +1 per down, -1 per 3 min
  standing, 0 at a lamp rest, in the Hunter's Dream or after a full death). Every button but Options is masked, the stick
  is held still (the camera still moves), and the lying animation 101280 plays after 100 ms; nothing can hit the hunter while falling (until the loop 101281 shows) or getting up (101282); revive strikes and the team swap start with the loop, and the down timer starts once the held loop 101281 shows (8 s at most).
- **Revive.** A teammate's strike on the downed body empties the ring: Light 10, Medium 15, Heavy 20, Colossal 25,
  Gun 5; R2 x1.3, charged R2 x2, rounded down. The weapon class comes from the weapon's moveset category
  (`ClassForCategory`; dump with `tools/revive/dump_weapon_categories.py`). The ring refills slowly once nobody has
  struck for 3.5 s. An empty ring gets the hunter up at 50% HP with 2 s of grace (animation 101282; controls held and no hits while it plays).
- **Ends in death** when the 15 s timer runs out (no timer during a boss fight), the hunter holds Circle for 2 s to give
  up, nobody is left standing (one wipe for the whole party: `HostWipeKillNow`), or the rule is switched off. A loading
  screen or a lost session ends the down quietly (no kill).
- **Never a down:** an invasion, a friendly-fire kill by a teammate, a fall into the void, the game's own kills
  (`Instant` callers).
- **Others see:** a ring over the downed hunter (crimson segments, grey for the rest, a thin timer ring), the downed
  body on team 21 (hits land even with friendly fire off), and enemies this game runs let go of downed hunters and go
  for a standing one. A red glow (SpEffect 9026, the invader's phantom look) sits on the downed member's copy;
  see `BB_PARTY_DOWN_REVIVE_FX`.

## The numbers

| Down number | Segments | Revive HP per segment | Total | Refill rate |
|---|---|---|---|---|
| 1st | 1 | 40 | 40 | 2 per s |
| 2nd | 2 | 45 | 90 | 9 per s |
| 3rd and later | 3 | 80 | 240 | 40 per s |

- Outer timer 15 s, started once the hunter lies (the loop 101281 shows; 8 s after the blow at most). Outside boss
  fights only. Each revive strike pauses the timer and the refill; after 3.5 s without one they run again.
- Revive damage by weapon class (fixed; attack rating and upgrades don't count; R2 x1.3, charged R2 x2, rounded down):
  Light 10 (Blade of Mercy, Threaded Cane, Reiterpallasch, Rakuyo, Beast Claw, Simon's Bowblade, bare fists, Kos
  Parasite), Medium 15 (Saw Cleaver, Saw Spear, Beasthunter Saif, Chikage, Tonitrus, Stake Driver, Church Pick, Rifle
  Spear, Fist of Gratia, torches, shields; also any unknown or modded weapon), Heavy 20 (Hunter Axe, Burial Blade,
  Beast Cutter, Boom Hammer, Holy Moonlight Sword, Bloodletter), Colossal 25 (Kirkhammer, Ludwig's Holy Blade,
  Logarius' Wheel, Whirligig Saw, Amygdalan Arm), Guns 5.
- Down count ("penalty"): +1 per down (max 3), -1 per 180 s standing; a lamp (rest, menu or trip), the Hunter's
  Dream or a full death resets it.
- The ring (`party_hud.cpp`): three 120 degree segments with 6 degree gaps, crimson `#6E0D14` filled and grey
  `#5F5E5A` empty, a thin timer ring (`#A32931` on `#444441`) shrinking clockwise, about 32 px radius at 10 m
  (clamped 16-40 px), hidden beyond 40 m. The downed hunter sees their own ring at the lower centre with the give-up
  text.

## Hooks and offsets (ours: bbhost - 0x400000, 1.09 eboot)

| What | Where |
|---|---|
| IsNoDead filter (`HookValueFilter`) | `0x01A57923`, resumes `0x01A5792A`; callers classified by `ClassifyCaller` |
| Hit observer (before / after the game's handler) | `hit_effects` hook on `0x01A2A770` (`SetHitObserver`) |
| Hit gate (where a strike on a downed body is counted) | `0x018B79E0` (`ReplacePrologue`; rdi = the hit record, rsi = the defender chr, rdx = the attacking side). The downed pose sets bit 1 of the chr's damage data +0x1BC (data = [[chr+0x3B0]+0x08]), and the gate's "may this be hit" check `0x01A29C40` then refuses the hit (live, 2026-12-10): no blood, sound or flinch. For our strike on a downed body, bits 0 and 1 are cleared for the length of the call. The strike is counted at the gate, where the attacker side names the local player. 250 ms debounce per target |
| Hit-body layer of a downed copy | `[[chr+0x58]+0x20]+0xA8` (hit filter): a downed member's copy whose layer is not the alive 8 (seen: `01000010` on a guest's copy after its down) is set back with the game's own setter `0x01812400(obj, filter)`; each change is logged (first 40) |
| Down / get-up animation | `0x013CBFD0(10000, anim, 0, 0)`, asked again every 300 ms until the chr's current animation (animation module +0x18, ten-slot history) is 101280 or 101281: the request is dropped unless the gate (chr +0x3B0 -> +0x58 -> +0x08 -> +0x3B0 -> +0x30, byte +0x384) is open |
| Kill | `0x018BF9A0(chr)` after clearing +0x1E3 bit 5 (what Lua ForceDead does) |
| Player died flag | `0x5556678` -> +0x1522 (raised by ChrIns_OnDeath; only a rise after the down began counts) |
| Targeting (enemies forget) | `[[[enemy+0x3B8]+0xB0]+0x560]`, vtable `0x0531B9F0` / `0x05366280`, add-target `0x012B2960` |
| Pad | `runtime_pad_revive_mask`, `runtime_pad_raw_buttons`, `runtime_pad_revive_hold_move` (`src/runtime_pad.c`) |

Events (reliable, `post_event`): `revive_state` (a downed hunter's state, 4 Hz; relayed by the host to everyone) and
`revive_hit` (a strike: target slot and amount; the host passes it to the target).

## Decisions

- **Hold the hunter at 1 HP instead of letting them die.** The IsNoDead filter keeps the death script and "YOU DIED"
  from starting, and the body stays a live character that can be struck and can lie down. Reviving a corpse in place
  was dropped (the death animation and screen play, and a corpse can't be hit). Yharnam Together's code was not
  ported: its state goes over a different network layer; its findings (addresses, pitfalls) carried over.
- **No "teammate nearby" condition** (author's decision): a hunter nobody can reach can give up, the timer ends it
  outside boss fights, and a full wipe ends it everywhere. An invasion never downs anyone (a downed body on team 21
  would be the invader's ally); with friendly fire on, a teammate's lethal hit is a real death.
- **Each hunter's own game owns their revive state** (down count, ring, timer) and sends it on every change and every
  250 ms; the striker's game detects its own hits and sends `revive_hit`; every game draws the rings from the
  states it receives. A state older than 3 s counts as unknown, so a dropped link can't hold the party down.
- **Team 21** (the game's invader team) on the other games' copy of a downed member: enemies treat it as an ally and
  leave it alone, and party members can hit it without friendly fire. Nightwatch's spare teams (22, 5) are not used:
  `InvaderTick` closes the invader team when no invasion runs. The copy only moves there once the hunter lies.
  Lock-on onto a downed body is kept on purpose (it helps aim the strikes).
- **Nothing can hit a falling or getting-up hunter** (one check at the hit gate), so neither animation is cut short
  and the timer is fair. The get-up starts 350 ms after the revive, because the revive's own strike leaves a flinch
  (animation 8000) that would replace it, and is asked again if cut off.
- **The animations** were picked in game by browsing every animation the game's behaviour accepts; sitting poses, the
  item pickup and other gestures were rejected by eye. A request is dropped unless the animation gate is open, so
  the pose is asked again every 300 ms until the game shows it (Yharnam Together's kneel failed on exactly this).
- **The wipe** counts downed members like dead ones in Nightwatch's own wipe count, and counts each member once (and
  never the host itself), so the party takes one respawn load together. "Standing" means alive and not downed, or
  connected and in a loading screen; a member with no update for 3 s is not standing.
- **No level loss** when the timer runs out (Bloodborne has none; a normal death drops echoes). A lost session or a
  loading screen ends a down quietly. With the rule off, Nightwatch behaves exactly as before (`revive_off`).

## Tests

- Unit: `party-revive-rules-test` (going down or not, segment totals, the 3.5 s refill, the timer and boss fights, the
  timer waiting for the fall, revive at 50%, the down count, weapon classes and multipliers, the wipe decision, stale
  states) and `party-hud-test` (the ring).
- Co-op scenarios (`tools/qa_scenarios.json`, all in the release list; run one with
  `python tools/qa.py run --only coop --scenario <row>`). The test director's kills never reach the game's IsNoDead
  check, so `BB_PARTY_DOWN_REVIVE_TEST` sends one lethal hit through it:
  - `revive_timer`: rule on; the guest goes down, the host sees the glow, the timer ends it in a real death.
  - `revive_strikes`: the host locks on to the downed guest and strikes it up.
  - `revive_wipe`: a host and two guests all go down; one wipe, one respawn together, no timer death.
  - `revive_off`: rule off; the same lethal hit is a real death and nobody goes down.
- The check list at the end is what the scenarios cannot show.

## Not done / limits

- Not built: an edge marker for off-screen downed teammates.
- The attack kind (heavy or charged R2) is read from the last R2 release within 1.2 s, not from the swing itself: an
  unrelated release just before a light hit can make it count as heavy.
- A strike within 300 ms of an L2 press counts by the left-hand weapon, also when the swing was a right-hand one.
- A teammate whose link drops, or who leaves on purpose, still counts as standing for 5 s before the wipe rule
  stops counting them.
- A modified client can still revive a teammate at up to 100 revive HP a second (the host's per-sender budget); the
  amount is not checked against what the sender struck.
- No level loss when the timer runs out (Bloodborne has none; a normal death drops echoes).
- Nothing to configure beyond on / off (the numbers above are constants).
- Parties that mix builds with and without this feature are not supported (Nightwatch already requires one release).
- A lethal hit from a real enemy is checked only by hand; the scenarios use the test switch. The launcher's own toggle
  is not driven by any scenario (they set the rule through the environment).

## In-game check list (two instances: `tools/Play-Two.cmd`)

The scenarios `revive_timer`, `revive_strikes`, `revive_wipe` and `revive_off` (tools/qa_scenarios.json) run the hooks headless; this
list is what they cannot show, for the author's own test.

1. Rule off: a killing blow kills as before. Rule on: the hunter is down, lying, on both games.
2. The other game shows the ring over the body; the downed hunter sees their own ring with the give-up text
   (the text names the button by the `button_prompts` setting).
3. Revive by strikes: a light weapon, R2, charged R2, a gun (L2 held). Log with `BB_PARTY_DOWN_REVIVE_LOG=1`:
   `hit on slot N: class .. attack .. = amount` and `hit from slot M for .. left`.
4. The timer runs out (15 s): real death. Hold Circle 2 s: real death.
5. Enemies leave the downed hunter alone and go for the standing one.
6. Both down: one wipe to the lamp. A boss fight: no timer.
7. The rule switched off while down; a loading screen while down; poison while down.
8. The count: a second down shows 2 segments, a third 3; a full death and any lamp use (rest, menu, trip) reset it to 1.
9. A fall into the void is a real death, no down. An invader's kill is a real death.
10. A Nocturne weapon striking a downed hunter: its class from the dump (medium if its category is new).
11. After a revive: 2 s with no damage, then normal. A hit in the grace leaves HP unchanged.
12. A downed hunter glows red on the other game (not on their own); the glow ends when they get up or die, and does not show during an invasion.
13. The downed hunter cannot be pushed to a real death by a second lethal blow; the death flag only ends a down when
    the game killed the hunter.
