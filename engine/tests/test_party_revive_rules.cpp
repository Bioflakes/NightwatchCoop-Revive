// SPDX-License-Identifier: GPL-3.0-or-later
// Down and revive (gpu/shim/party/party_revive_rules.h). Build and run:
// ninja -C out/gpu party-revive-rules-test && out/gpu/party-revive-rules-test.exe
#include "party/party_revive_rules.h"
#include "party/party_death_rules.h"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

using namespace coop::revive;

static int g_failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (!(cond)) {                                                           \
            ++g_failures;                                                        \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        }                                                                        \
    } while (0)

static void TestBeginDownSegments() {
    CHECK(BeginDown(0, 0).segments == 1 && BeginDown(0, 0).total == 40);
    CHECK(BeginDown(1, 0).segments == 2 && BeginDown(1, 0).total == 90);
    CHECK(BeginDown(2, 0).segments == 3 && BeginDown(2, 0).total == 240);
    CHECK(BeginDown(7, 0).segments == 3);
}
static void TestHostWipeCount() {
    using coop::deathrules::Wiped;
    CHECK(!Wiped(2, 0, SeenDownWithRevive({{1, false, true}, {2, false, false}})));  // one guest downed, one standing
    CHECK(Wiped(2, 0, SeenDownWithRevive({{1, false, true}, {2, false, true}})));    // both downed
    CHECK(Wiped(2, 0, SeenDownWithRevive({{1, true, false}, {2, false, true}})));    // one dead, one downed
    CHECK(SeenDownWithRevive({{1, true, true}, {2, false, false}}) == 1);            // dead with a fresh down state: once
    CHECK(!Wiped(2, 0, SeenDownWithRevive({{1, true, true}, {2, false, false}})));
}

static void TestForgetsTargetNode() {
    const std::vector<std::uint32_t> d = {0x10, 0x20};
    CHECK(ForgetsTargetNode(1, 1, 0x10, d) && ForgetsTargetNode(0x81, 1, 0x20, d));  // current target, bit 7 ignored
    CHECK(!ForgetsTargetNode(7, 1, 0x10, d));                                         // a memory node stays
    CHECK(!ForgetsTargetNode(1, 2, 0x10, d) && !ForgetsTargetNode(1, 1, 0x30, d));    // other kind / another hunter
    CHECK(!ForgetsTargetNode(1, 1, 0x10, {}));
}

static void TestAttackFromR2() {
    CHECK(AttackFromR2(1700, 1000, 800) == Attack::Charged && AttackFromR2(1700, 1000, 200) == Attack::Heavy &&
          AttackFromR2(2300, 1000, 800) == Attack::Normal && AttackFromR2(1700, 0, 0) == Attack::Normal);
}

static void TestReviveDamage() {
    CHECK(ReviveDamage(WeaponClass::Light, Attack::Normal) == 10);
    CHECK(ReviveDamage(WeaponClass::Medium, Attack::Heavy) == 19);    // 15 * 1.3 = 19.5
    CHECK(ReviveDamage(WeaponClass::Heavy, Attack::Charged) == 40);
    CHECK(ReviveDamage(WeaponClass::Colossal, Attack::Heavy) == 32);  // 25 * 1.3 = 32.5
    CHECK(ReviveDamage(WeaponClass::Gun, Attack::Normal) == 5);
    CHECK(ClassForCategory(-12345) == WeaponClass::Medium);
}
static void TestHitPausesAndRefill() {
    DownState s = BeginDown(2, 0);                     // 240
    CHECK(ApplyHit(s, 100, 1000) == Outcome::StillDown && s.left == 140);
    CHECK(Tick(s, 4000, 3000, false) == Outcome::StillDown && s.left == 140 && s.timer_ms == kTimerMs);  // paused
    CHECK(Tick(s, 5500, 1000, false) == Outcome::StillDown && s.left == 180 && s.timer_ms == kTimerMs - 1000);
}
static void TestReviveAndTimer() {
    DownState s = BeginDown(0, 0);
    CHECK(ApplyHit(s, 25, 0) == Outcome::StillDown);
    CHECK(ApplyHit(s, 25, 100) == Outcome::Revived && s.left == 0);
    DownState t = BeginDown(0, 0);
    CHECK(Tick(t, 20000, 15000, false) == Outcome::TimerDeath);
    DownState b = BeginDown(0, 0);
    CHECK(Tick(b, 20000, 15000, true) == Outcome::StillDown && b.timer_ms == kTimerMs);  // boss fight
    CHECK(RevivedHp(1000) == 500 && RevivedHp(1) == 1);
}
static void TestTwoStrikersSum() {
    DownState s = BeginDown(1, 0);                     // 90
    CHECK(ApplyHit(s, 50, 10) == Outcome::StillDown);
    CHECK(ApplyHit(s, 50, 10) == Outcome::Revived && s.left == 0);
    CHECK(ApplyHit(s, 50, 20) == Outcome::Revived && s.left == 0);  // no negative, still revived
}
static void TestSegmentFill() {
    DownState s = BeginDown(2, 0);                     // 3 x 80
    s.left = 200;
    CHECK(SegmentFill(s, 0) == 1.0f && SegmentFill(s, 1) == 1.0f && SegmentFill(s, 2) == 0.5f);
    DownState one = BeginDown(0, 0);
    CHECK(SegmentFill(one, 1) == -1.0f && SegmentFill(one, 2) == -1.0f);
}
static void TestPenalty() {
    Penalty p;
    p.Down(); p.Down(); p.Down(); p.Down();
    CHECK(p.value == 3);
    p.Up(3);
    p.Tick(3 + kDecayMs - 1); CHECK(p.value == 3);
    p.Tick(3 + kDecayMs);     CHECK(p.value == 2);
    p.Rest();                 CHECK(p.value == 0);
}
static void TestFirstDownOneSegment() {
    Penalty p;                                   // a fresh hunter
    const DownState d = BeginDown(p.value, 0);   // the order the tick uses: BeginDown, then Down
    p.Down();
    CHECK(d.segments == 1 && d.total == 40 && p.value == 1);
}
static void TestDownTimeNotDecay() {
    Penalty p;
    p.Down();                                    // down at t = 0, 200 s in a boss fight (no Tick while down)
    p.Up(200000);                                // revived
    p.Tick(200001);
    CHECK(p.value == 1);                         // unchanged: the 180 s count starts at the revive
}
static void TestEveryLethalCheckHeldWhileDown() {
    CHECK(ClassifyCaller(0x01A2FB4A) == LethalCheck::Lethal);  // poison and other status effects
    CHECK(KeepAlive(LethalCheck::Lethal, 0, false, true, false, false));
    CHECK(KeepAlive(LethalCheck::AfterHit, 0, false, true, false, false));
    CHECK(!KeepAlive(LethalCheck::AfterHit, 5, false, true, false, false));  // not lethal: the game's answer
    CHECK(!KeepAlive(LethalCheck::Instant, 0, true, true, false, false));    // forced deaths stay real
    CHECK(ClassifyCaller(0x018BF9EE) == LethalCheck::Instant && ClassifyCaller(0x1234) == LethalCheck::Other);
    CHECK(InVoid(LethalCheck::Lethal, true) == LethalCheck::Instant &&
          InVoid(LethalCheck::Lethal, false) == LethalCheck::Lethal &&
          InVoid(LethalCheck::AfterHit, true) == LethalCheck::AfterHit);  // resolved in KeepAlive, below
    CHECK(!KeepAlive(LethalCheck::AfterHit, 0, true, false, false, true));  // a lethal hit in the void: real death
    CHECK(KeepAlive(LethalCheck::AfterHit, 0, true, false, false, false));
}
static void TestZeroHitDoesNotPause() {
    DownState s = BeginDown(0, 0);
    ApplyHit(s, 10, 1000);
    CHECK(ApplyHit(s, 0, 4000) == Outcome::StillDown && s.last_hit_ms == 1000);
    CHECK(ApplyHit(s, -5, 4000) == Outcome::StillDown && s.last_hit_ms == 1000);
}
static void TestMayGoDown() {
    CHECK(MayGoDown(true, true, false, false));
    CHECK(!MayGoDown(false, true, false, false) && !MayGoDown(true, false, false, false));
    CHECK(!MayGoDown(true, true, true, false) && !MayGoDown(true, true, false, true));
    const std::vector<std::uint64_t> chrs{0x1000, 0x2000};
    CHECK(TeammateKill(true, 0x2000, chrs) && !TeammateKill(false, 0x2000, chrs));
    CHECK(!TeammateKill(true, 0x3000, chrs) && !TeammateKill(true, 0, chrs));  // an enemy, no attacker
}
static void TestStaleMemberNotStanding() {
    CHECK(!Standing({false, true, false}) && Standing({true, true, false}) && !Standing({true, true, true}));
    CHECK(Wiped({{false, true, false}, {true, true, true}}) && !Wiped({{true, true, false}}) && Wiped({}));
}
static void TestLoadingMemberStands() {
    CHECK(Standing({false, false, false, true}));   // stale vitals, but connected and in a loading screen
    CHECK(!Wiped({{false, false, false, true}}));
    CHECK(!Standing({false, false, true, true}));   // a downed member never stands
}
static void TestRuleOffEndsDown() { CHECK(NextEnd(Outcome::StillDown, false, false, false, 0) == DownEnd::RuleOff); }
static void TestLoadEndsDown() {
    CHECK(NextEnd(Outcome::Revived, true, true, false, 0) == DownEnd::Load);
    CHECK(NextEnd(Outcome::StillDown, true, true, true, 0) == DownEnd::Wipe);  // the wipe's own respawn load
}
static void TestEndPriority() {
    CHECK(NextEnd(Outcome::Revived, true, false, true, 0) == DownEnd::Revived);  // revived: standing, no wipe
    CHECK(NextEnd(Outcome::StillDown, true, false, true, 0) == DownEnd::Wipe);
    CHECK(NextEnd(Outcome::TimerDeath, true, false, false, 0) == DownEnd::Timer);
    CHECK(NextEnd(Outcome::StillDown, true, false, false, 1999) == DownEnd::None);
    CHECK(NextEnd(Outcome::StillDown, true, false, false, 2000) == DownEnd::GiveUp);
}
static void TestHostWipeKill() {
    CHECK(!HostWipeKillNow(1, 0, 0));    // the guest's death not counted yet: wait
    CHECK(HostWipeKillNow(1, 1, 0));     // every guest counted: one load for everyone
    CHECK(HostWipeKillNow(1, 0, 3000));  // kWipeKillWaitMs fallback
    CHECK(HostWipeKillNow(0, 0, 0));     // no guests
}
// Categories from vanilla 1.09 EquipParamWeapon (tools/revive/dump_weapon_categories.py), one per spec weapon.
static void TestWeaponCategories() {
    using C = WeaponClass;
    // Light: Blade of Mercy, Threaded Cane, Reiterpallasch, Rakuyo, Beast Claw, Simon's Bowblade,
    // Bare Fists (42, shared with Kos Parasite: Light too)
    for (int cat : {27, 127, 40, 144, 47, 149, 42}) CHECK(ClassForCategory(cat) == C::Light);
    // Medium: Saw Cleaver, Saw Spear, Beasthunter Saif, Chikage, Tonitrus, Stake Driver, Church Pick,
    // Rifle Spear, Fist of Gratia, torches, shields
    for (int cat : {28, 38, 140, 29, 33, 22, 147, 36, 151, 25, 20}) CHECK(ClassForCategory(cat) == C::Medium);
    // Heavy: Hunter Axe, Burial Blade, Beast Cutter, Boom Hammer, Holy Moonlight Sword, Bloodletter
    for (int cat : {30, 37, 141, 145, 143, 146}) CHECK(ClassForCategory(cat) == C::Heavy);
    // Colossal: Kirkhammer, Ludwig's Holy Blade, Logarius' Wheel, Whirligig Saw, Amygdalan Arm
    for (int cat : {48, 34, 35, 148, 142}) CHECK(ClassForCategory(cat) == C::Colossal);
    // Guns: Hunter Pistol, Hunter Blunderbuss, Ludwig's Rifle, Evelyn, Repeating Pistol, Cannon, Rosmarinus,
    // Flamesprayer, Gatling Gun, Church Cannon, Piercing Rifle
    for (int cat : {24, 41, 130, 128, 129, 31, 39, 132, 150, 152, 153}) CHECK(ClassForCategory(cat) == C::Gun);
    // Unknown categories: medium
    for (int cat : {0, 155, 999}) CHECK(ClassForCategory(cat) == C::Medium);
}
static void TestJsonRoundTrip() {
    StateMsg m{2, Phase::Down, 3, 120, 240, 9000, true}, back;
    CHECK(FromJson(ToJson(m), &back) && back.slot == 2 && back.phase == Phase::Down && back.left == 120 &&
          back.timer_running);
    HitMsg h{1, 19}, hb;
    CHECK(FromJson(ToJson(h), &hb) && hb.target == 1 && hb.amount == 19);
    CHECK(!FromJson(std::string("not json"), &back));
    // Peer input: out-of-range numbers don't cast badly, hits and slots are range-checked.
    CHECK(!FromJson(std::string("{\"slot\":1e300,\"phase\":1}"), &back));
    CHECK(FromJson(std::string("{\"slot\":1,\"phase\":1,\"segments\":1,\"left\":-1e30,\"total\":1e20,\"timer_ms\":1e30,\"timer_running\":false}"), &back) &&
          back.left == 0 && back.total == kMaxTotal && back.timer_ms == kTimerMs);
    CHECK(!FromJson(std::string("{\"target\":0,\"amount\":2000000000}"), &hb));
    CHECK(!FromJson(std::string("{\"target\":0,\"amount\":0}"), &hb) && !FromJson(std::string("{\"target\":-1,\"amount\":5}"), &hb));
    CHECK(FromJson(std::string("{\"target\":3,\"amount\":50}"), &hb) && hb.target == 3 && hb.amount == 50);
}

static void TestTimerWaitsForTheFall() {
    DownState s = BeginDown(0, 0);
    s.timer_held = true;
    CHECK(Tick(s, 20000, 16000, false) == Outcome::StillDown && s.timer_ms == kTimerMs);
    s.timer_held = false;
    CHECK(Tick(s, 21000, 1000, false) == Outcome::StillDown && s.timer_ms == kTimerMs - 1000);
}

static void TestHitBudget() {
    HitBudget b;
    CHECK(HitBudgetAllows(b, 50, 5000));            // the first hit opens the window
    CHECK(HitBudgetAllows(b, 50, 5400));            // 100 in the second: the most
    CHECK(!HitBudgetAllows(b, 5, 5900));            // one more in the same second: dropped
    CHECK(HitBudgetAllows(b, 50, 6000));            // a second after the window began: a fresh one
    CHECK(HitBudgetAllows(b, 25, 6100) && HitBudgetAllows(b, 25, 6200));
    CHECK(!HitBudgetAllows(b, 1, 6300));
    HitBudget c;                                    // a burst after a stall: four hits of 25 count, the fifth does not
    int ok = 0;
    for (int i = 0; i < 5; ++i) ok += HitBudgetAllows(c, 25, 9000) ? 1 : 0;
    CHECK(ok == 4);
}
static void TestStandingWhileAway() {
    CHECK(!StandingWhileAway(0, 10000));                       // not away
    CHECK(StandingWhileAway(1000, 1000 + kReconnectGraceMs - 1));
    CHECK(!StandingWhileAway(1000, 1000 + kReconnectGraceMs)); // the grace is over
}
int main() {
    TestHitBudget();
    TestStandingWhileAway();
    TestBeginDownSegments();
    TestReviveDamage();
    TestAttackFromR2();
    TestForgetsTargetNode();
    TestHostWipeCount();
    TestHitPausesAndRefill();
    TestReviveAndTimer();
    TestTwoStrikersSum();
    TestSegmentFill();
    TestPenalty();
    TestFirstDownOneSegment();
    TestDownTimeNotDecay();
    TestEveryLethalCheckHeldWhileDown();
    TestMayGoDown();
    TestStaleMemberNotStanding();
    TestLoadingMemberStands();
    TestRuleOffEndsDown();
    TestLoadEndsDown();
    TestEndPriority();
    TestHostWipeKill();
    TestWeaponCategories();
    TestZeroHitDoesNotPause();
    TestTimerWaitsForTheFall();
    TestJsonRoundTrip();
    if (g_failures) {
        std::fprintf(stderr, "party-revive-rules-test: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("party-revive-rules-test: ok\n");
    return 0;
}
