/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "gtest/gtest.h"

#include <algorithm>
#include <unordered_set>
#include <vector>

#include "Ai/Dungeon/DungeonClear/Data/DungeonBossInfo.h"
#include "Ai/Dungeon/DungeonClear/Util/DcFinalSweep.h"
#include "DcSourceScan.h"

// The final sweep is pure: boss list + completed mask + budget state in, the
// boss to re-target (and the gate objectives to reopen) out. The fixture is the
// Blackrock Depths Upper City tail of the Nov 12 run that lost a full clear:
// Hurley 11, Phalanx 12, Ribbly 13, Plugger 14, with Phalanx skipped mid-run.

namespace
{
    constexpr uint32 HURLEY = 9537, PHALANX = 9502, RIBBLY = 9543, PLUGGER = 9499;
    constexpr uint32 ALE_RUN = 900002, EMPEROR = 9019;

    DungeonBossInfo Boss(uint32 entry, uint32 bit, int32 order = -1)
    {
        DungeonBossInfo b;
        b.entry = entry;
        b.encounterIndex = bit;
        b.orderOverride = order;
        return b;
    }

    DungeonBossInfo Gate(uint32 entry, uint32 bit, int32 order)
    {
        DungeonBossInfo b = Boss(entry, bit, order);
        b.kind = DungeonAnchorKind::Objective;
        b.doneWithBossBit = true;
        return b;
    }

    // Clear order: Hurley, Ribbly, ale run (gates Phalanx), Phalanx, Plugger, Emperor.
    std::vector<DungeonBossInfo> Roster()
    {
        return {Boss(HURLEY, 11, 11),  Boss(RIBBLY, 13, 12), Gate(ALE_RUN, 12, 12),
                Boss(PHALANX, 12, 13), Boss(PLUGGER, 14),    Boss(EMPEROR, 18)};
    }

    uint32 Mask(std::initializer_list<uint32> bits)
    {
        uint32 m = 0;
        for (uint32 b : bits)
            m |= 1u << b;
        return m;
    }

    DcFinalSweep::Decision RunSweep(std::vector<DungeonBossInfo> const& bosses, uint32 mask,
                               DcFinalSweep::State& st, uint32 now = 1000,
                               std::unordered_set<uint32> corpses = {})
    {
        return DcFinalSweep::Decide(
            bosses, mask, st, now, [](DungeonBossInfo const&) { return false; },
            [&](uint32 e) { return corpses.count(e) != 0; });
    }
}

TEST(DcFinalSweepTest, IncidentMaskLackingBit12SweepsPhalanxAndItsAleRun)
{
    // 520191 in the incident = every bit but 12; here the BRD tail with the Emperor down.
    DcFinalSweep::State st;
    uint32 const mask = Mask({11, 13, 14, 18});
    auto d = RunSweep(Roster(), mask, st);
    ASSERT_EQ(d.outcome, DcFinalSweep::Outcome::Sweep);
    EXPECT_EQ(d.target, PHALANX);
    EXPECT_EQ(d.missingMask, 1u << 12);
    EXPECT_EQ(d.attempt, 1u);
    // The boss and the objective that opens it come back together.
    EXPECT_NE(std::find(d.reopen.begin(), d.reopen.end(), PHALANX), d.reopen.end());
    EXPECT_NE(std::find(d.reopen.begin(), d.reopen.end(), ALE_RUN), d.reopen.end());
    EXPECT_EQ(d.reopen.size(), 2u);
}

TEST(DcFinalSweepTest, AllBitsSetIsReallyCleared)
{
    DcFinalSweep::State st;
    auto d = RunSweep(Roster(), Mask({11, 12, 13, 14, 18}), st);
    EXPECT_EQ(d.outcome, DcFinalSweep::Outcome::NothingMissing);
    EXPECT_EQ(d.missingMask, 0u);
    EXPECT_TRUE(st.attempts.empty());
    EXPECT_EQ(st.startedMs, 0u);
}

TEST(DcFinalSweepTest, LowestClearOrderMissingBossIsSweptFirst)
{
    // Ribbly (order 12) and Phalanx (order 13) both missing: the clear order wins,
    // not the raw bit order.
    DcFinalSweep::State st;
    auto d = RunSweep(Roster(), Mask({11, 14, 18}), st);
    ASSERT_EQ(d.outcome, DcFinalSweep::Outcome::Sweep);
    EXPECT_EQ(d.target, RIBBLY);
    EXPECT_EQ(d.missingMask, Mask({12, 13}));
    // Ribbly has no gate objective at its bit here: Phalanx's ale run (bit 12) is
    // NOT a Ribbly gate (bit 13), so it must not be reopened for him.
    EXPECT_EQ(d.reopen.size(), 1u);
}

TEST(DcFinalSweepTest, GateObjectiveKeyedToAnotherBitIsLeftAlone)
{
    DcFinalSweep::State st;
    auto roster = Roster();
    // Mask lacks only Plugger (14): nothing gates it, only the boss reopens.
    auto d = RunSweep(roster, Mask({11, 12, 13, 18}), st);
    ASSERT_EQ(d.outcome, DcFinalSweep::Outcome::Sweep);
    EXPECT_EQ(d.target, PLUGGER);
    EXPECT_EQ(d.reopen, std::vector<uint32>{PLUGGER});
}

TEST(DcFinalSweepTest, PerBossAttemptBudgetIsBounded)
{
    DcFinalSweep::State st;
    uint32 const mask = Mask({11, 13, 14, 18});
    for (uint32 i = 1; i <= DcFinalSweep::kMaxAttemptsPerBoss; ++i)
    {
        auto d = RunSweep(Roster(), mask, st, 1000 + i);
        ASSERT_EQ(d.outcome, DcFinalSweep::Outcome::Sweep);
        EXPECT_EQ(d.attempt, i);
    }
    // Skipped again after every sweep: the skip now stands.
    auto spent = RunSweep(Roster(), mask, st, 5000);
    EXPECT_EQ(spent.outcome, DcFinalSweep::Outcome::BudgetSpent);
    EXPECT_EQ(spent.missingMask, 1u << 12);
    EXPECT_EQ(st.attempts[PHALANX], DcFinalSweep::kMaxAttemptsPerBoss);
}

TEST(DcFinalSweepTest, SpentBossDoesNotBlockAnotherMissingBoss)
{
    DcFinalSweep::State st;
    st.attempts[RIBBLY] = DcFinalSweep::kMaxAttemptsPerBoss;
    st.startedMs = 1000;
    auto d = RunSweep(Roster(), Mask({11, 14, 18}), st, 2000);
    ASSERT_EQ(d.outcome, DcFinalSweep::Outcome::Sweep);
    EXPECT_EQ(d.target, PHALANX);
}

TEST(DcFinalSweepTest, TotalTimeCapStopsTheSweep)
{
    DcFinalSweep::State st;
    uint32 const mask = Mask({11, 13, 14, 18});
    ASSERT_EQ(RunSweep(Roster(), mask, st, 1000).outcome, DcFinalSweep::Outcome::Sweep);
    // Just inside the cap: still sweeps (second attempt).
    EXPECT_EQ(RunSweep(Roster(), mask, st, 1000 + DcFinalSweep::kTotalCapMs - 1).outcome,
              DcFinalSweep::Outcome::Sweep);
    DcFinalSweep::State st2;
    ASSERT_EQ(RunSweep(Roster(), mask, st2, 1000).outcome, DcFinalSweep::Outcome::Sweep);
    auto capped = RunSweep(Roster(), mask, st2, 1000 + DcFinalSweep::kTotalCapMs);
    EXPECT_EQ(capped.outcome, DcFinalSweep::Outcome::TimeCapped);
    EXPECT_EQ(capped.missingMask, 1u << 12);
}

TEST(DcFinalSweepTest, TimeCapSurvivesMillisecondClockWrap)
{
    DcFinalSweep::State st;
    uint32 const mask = Mask({11, 13, 14, 18});
    uint32 const start = 0xFFFFFFFFu - 1000u;
    ASSERT_EQ(RunSweep(Roster(), mask, st, start).outcome, DcFinalSweep::Outcome::Sweep);
    EXPECT_EQ(RunSweep(Roster(), mask, st, start + 5000u).outcome, DcFinalSweep::Outcome::Sweep);
}

TEST(DcFinalSweepTest, CorpseIsNeverASweepTarget)
{
    // Dead with the bit not flipped yet: transient, it dies into its bit on its own.
    DcFinalSweep::State st;
    auto d = RunSweep(Roster(), Mask({11, 13, 14, 18}), st, 1000, {PHALANX});
    EXPECT_EQ(d.outcome, DcFinalSweep::Outcome::NothingMissing);
    EXPECT_EQ(d.missingMask, 0u);  // a corpse lends no bit to the log
    EXPECT_TRUE(st.attempts.empty());
}

TEST(DcFinalSweepTest, SkipByDesignBossIsNeverMissing)
{
    DcFinalSweep::State st;
    auto roster = Roster();
    for (auto& b : roster)
        if (b.entry == PHALANX)
            b.skipByDesign = true;
    EXPECT_EQ(RunSweep(roster, Mask({11, 13, 14, 18}), st).outcome,
              DcFinalSweep::Outcome::NothingMissing);
}

TEST(DcFinalSweepTest, InstanceDoneBossWithoutABitIsNotMissingAndIsKeptOutOfTheMask)
{
    // A boss the instance script finishes (no DBC bit): done by the predicate is not
    // missing; not done is missing but contributes no bit to the log mask.
    DcFinalSweep::State st;
    auto roster = Roster();
    DungeonBossInfo gw = Boss(777, 0);
    gw.doneBossStateIndex = 3;
    roster.push_back(gw);
    uint32 const full = Mask({11, 12, 13, 14, 18});
    auto done = DcFinalSweep::Decide(
        roster, full, st, 1000, [](DungeonBossInfo const& b) { return b.entry == 777; },
        [](uint32) { return false; });
    EXPECT_EQ(done.outcome, DcFinalSweep::Outcome::NothingMissing);
    auto open = RunSweep(roster, full, st);
    ASSERT_EQ(open.outcome, DcFinalSweep::Outcome::Sweep);
    EXPECT_EQ(open.target, 777u);
    EXPECT_EQ(open.missingMask, 0u);
}

TEST(DcFinalSweepTest, ObjectivesAloneAreNeverTheMissingThing)
{
    DcFinalSweep::State st;
    std::vector<DungeonBossInfo> roster{Boss(HURLEY, 11), Gate(ALE_RUN, 12, 12)};
    EXPECT_EQ(RunSweep(roster, Mask({11}), st).outcome, DcFinalSweep::Outcome::NothingMissing);
}

// --- Lower Blackrock Spire: the terminal boss ends the wing (wow-overseer#3639) ---
// Runs 1985877 and 2064265 ended at mask 491: the stall watchdog's `dc skip` took
// War Master Voone (bit 2) after Vosh'gajin, the run went on to Overlord
// Wyrmthalak (bit 8, the wing's terminal boss), and the terminal rule reported
// "All bosses cleared!" without ever running the sweep. Urok (bit 4) and Gizrul
// (bit 6) have no static spawn, so the wing's boss list never holds them.
namespace
{
    constexpr uint32 OMOKK = 9196, VOSH = 9236, VOONE = 9237, SMOLDERWEB = 10596;
    constexpr uint32 ZIGRIS = 9736, HALYCON = 10220, WYRMTHALAK = 9568;

    std::vector<DungeonBossInfo> LowerSpire()
    {
        return {Boss(OMOKK, 0),  Boss(VOSH, 1),    Boss(VOONE, 2),     Boss(SMOLDERWEB, 3),
                Boss(ZIGRIS, 5), Boss(HALYCON, 7), Boss(WYRMTHALAK, 8)};
    }

    std::vector<uint32> Entries(std::vector<DungeonBossInfo> const& v)
    {
        std::vector<uint32> out;
        for (auto const& b : v)
            out.push_back(b.entry);
        return out;
    }
}

TEST(DcFinalSweepTest, LowerSpireMask491SweepsTheSkippedVoone)
{
    DcFinalSweep::State st;
    auto d = RunSweep(LowerSpire(), 491u, st);
    ASSERT_EQ(d.outcome, DcFinalSweep::Outcome::Sweep);
    EXPECT_EQ(d.target, VOONE);
    EXPECT_EQ(d.missingMask, 1u << 2);
    EXPECT_EQ(d.attempt, 1u);
}

TEST(DcFinalSweepTest, PastTheTerminalBossOnlyASweptBossStaysATarget)
{
    // Voone skipped and Zigris (say) never reached: before any sweep nothing is
    // owed past the terminal boss, so the list empties and the sweep is asked.
    DcFinalSweep::State st;
    std::vector<DungeonBossInfo> cands{Boss(ZIGRIS, 5)};
    DcFinalSweep::KeepSweptOnly(cands, LowerSpire(), st);
    EXPECT_TRUE(cands.empty());

    // The sweep reopens Voone (lowest order missing); the rebuilt list holds Voone
    // and Zigris, and only Voone survives.
    auto d = RunSweep(LowerSpire(), 491u & ~(1u << 5), st);
    ASSERT_EQ(d.outcome, DcFinalSweep::Outcome::Sweep);
    ASSERT_EQ(d.target, VOONE);
    cands = {Boss(VOONE, 2), Boss(ZIGRIS, 5)};
    DcFinalSweep::KeepSweptOnly(cands, LowerSpire(), st);
    EXPECT_EQ(Entries(cands), std::vector<uint32>{VOONE});
}

TEST(DcFinalSweepTest, KeepSweptOnlyKeepsTheGateThatOpensASweptBoss)
{
    DcFinalSweep::State st;
    ASSERT_EQ(RunSweep(Roster(), Mask({11, 13, 14, 18}), st).target, PHALANX);
    std::vector<DungeonBossInfo> cands{Gate(ALE_RUN, 12, 12), Boss(PHALANX, 12, 13),
                                       Boss(PLUGGER, 14)};
    DcFinalSweep::KeepSweptOnly(cands, Roster(), st);
    EXPECT_EQ(Entries(cands), (std::vector<uint32>{ALE_RUN, PHALANX}));
}

TEST(DcFinalSweepTest, VooneSkippedAgainAfterBothSweepsEndsTheRun)
{
    DcFinalSweep::State st;
    ASSERT_EQ(RunSweep(LowerSpire(), 491u, st).outcome, DcFinalSweep::Outcome::Sweep);
    ASSERT_EQ(RunSweep(LowerSpire(), 491u, st).outcome, DcFinalSweep::Outcome::Sweep);
    EXPECT_EQ(RunSweep(LowerSpire(), 491u, st).outcome, DcFinalSweep::Outcome::BudgetSpent);
}

TEST(DcFinalSweepTest, TheTerminalPathRunsTheSweepBeforeItEndsTheRun)
{
    // NextDungeonBossValue used to return std::nullopt as soon as TerminalDone
    // read true, before the sweep. Pin the order: the terminal check, then the
    // sweep and KeepSweptOnly, and only then the terminal path's empty return.
    std::string const code = DcSourceScan::StripComments(DcSourceScan::ReadFile(
        DcSourceScan::ModuleSrc() / "Ai/Dungeon/DungeonClear/Value/NextDungeonBossValue.cpp"));
    std::size_t const terminal = code.find("DcRunWing::TerminalDone(");
    ASSERT_NE(terminal, std::string::npos);
    std::size_t const decide = code.find("DcFinalSweep::Decide(", terminal);
    std::size_t const keep = code.find("DcFinalSweep::KeepSweptOnly(", terminal);
    std::size_t const firstEmpty = code.find("return std::nullopt;", terminal);
    ASSERT_NE(decide, std::string::npos);
    ASSERT_NE(keep, std::string::npos);
    ASSERT_NE(firstEmpty, std::string::npos);
    EXPECT_LT(decide, firstEmpty);
    EXPECT_LT(keep, firstEmpty);
}

// ---- a boss who comes only when others are dead ----------------------------------
//
// Molten Core: Majordomo is summoned when seven bosses are dead. With one of them
// passed, the raid was walked to a Majordomo who was not there, and the sweep, which
// waits for an empty list, never began.
namespace
{
    constexpr uint32 LUCIFRON = 12118, GARR = 12057, GEDDON = 12056, MAJORDOMO = 12018;

    std::vector<DungeonBossInfo> Core()
    {
        DungeonBossInfo majordomo = Boss(MAJORDOMO, 40, 8);
        majordomo.doneBossStateIndex = 8;
        majordomo.needsDead = {GARR, GEDDON};
        // Listed first on purpose: the choice must not lean on the order.
        return {majordomo, Boss(LUCIFRON, 0), Boss(GARR, 3), Boss(GEDDON, 5)};
    }

    std::vector<uint32> Standing(uint32 mask, std::unordered_set<uint32> corpses = {})
    {
        std::vector<DungeonBossInfo> const bosses = Core();
        std::vector<uint32> out;
        for (DungeonBossInfo const* b :
             AnchorNeedsStanding(bosses[0], bosses, [&](DungeonBossInfo const& x) {
                 return AnchorDoneByEncounterMask(x, mask) || corpses.count(x.entry) != 0;
             }))
            out.push_back(b->entry);
        return out;
    }
}

TEST(DcFinalSweepTest, ABossWhoNeedsOthersDeadIsShutUntilTheyAre)
{
    EXPECT_EQ(Standing(Mask({0})), (std::vector<uint32>{GARR, GEDDON}));
    EXPECT_EQ(Standing(Mask({0, 5})), (std::vector<uint32>{GARR}));
    EXPECT_TRUE(Standing(Mask({3, 5})).empty());
    // The last of them lies dead and his bit is not set yet: open, not "all cleared".
    EXPECT_TRUE(Standing(Mask({5}), {GARR}).empty());
}

TEST(DcFinalSweepTest, ANeededBossWhoIsNotOnTheListHoldsNobodyShut)
{
    std::vector<DungeonBossInfo> bosses = Core();
    bosses[0].needsDead.push_back(424242);
    EXPECT_TRUE(AnchorNeedsStanding(bosses[0], bosses, [&](DungeonBossInfo const& b) {
                    return AnchorDoneByEncounterMask(b, Mask({3, 5}));
                }).empty());
}

TEST(DcFinalSweepTest, TheSweepTakesThePassedBossAndSpendsNothingOnTheShutOne)
{
    DcFinalSweep::State st;
    for (uint32 i = 1; i <= DcFinalSweep::kMaxAttemptsPerBoss; ++i)
    {
        auto const d = RunSweep(Core(), Mask({0, 5}), st);
        ASSERT_EQ(d.outcome, DcFinalSweep::Outcome::Sweep);
        EXPECT_EQ(d.target, GARR);
    }
    // His tries are spent: the sweep ends and does not turn to Majordomo instead.
    EXPECT_EQ(RunSweep(Core(), Mask({0, 5}), st).outcome, DcFinalSweep::Outcome::BudgetSpent);
    EXPECT_EQ(st.attempts.count(MAJORDOMO), 0u);
}

// ---- a raid ------------------------------------------------------------------------

TEST(DcFinalSweepTest, ARaidHasALongerClockAndAPartyKeepsItsOwn)
{
    auto const at = [](uint32 cap, uint32 now) {
        DcFinalSweep::State st;
        st.startedMs = 1000;
        return DcFinalSweep::Decide(
                   Core(), Mask({0, 5}), st, now, [](DungeonBossInfo const&) { return false; },
                   [](uint32) { return false; }, cap)
            .outcome;
    };
    uint32 const party = 1000 + DcFinalSweep::kTotalCapMs;
    uint32 const raid = 1000 + DcFinalSweep::kRaidTotalCapMs;
    EXPECT_EQ(at(DcFinalSweep::kTotalCapMs, party), DcFinalSweep::Outcome::TimeCapped);
    EXPECT_EQ(at(DcFinalSweep::kRaidTotalCapMs, party), DcFinalSweep::Outcome::Sweep);
    EXPECT_EQ(at(DcFinalSweep::kRaidTotalCapMs, raid), DcFinalSweep::Outcome::TimeCapped);
}

TEST(DcFinalSweepTest, TheRaidsLastWordNamesWhoStillStands)
{
    DcFinalSweep::State st;
    st.attempts[GARR] = DcFinalSweep::kMaxAttemptsPerBoss;
    std::vector<DungeonBossInfo> bosses = Core();
    bosses[0].name = "Majordomo";
    bosses[2].name = "Garr";
    auto const d = RunSweep(bosses, Mask({0, 5}), st);
    EXPECT_EQ(d.outcome, DcFinalSweep::Outcome::BudgetSpent);
    EXPECT_EQ(d.missing, (std::vector<std::string>{"Majordomo", "Garr"}));
    EXPECT_EQ(DcFinalSweep::RaidStopReason(d.missing),
              std::string(DcFinalSweep::kRaidStopPrefix) + "Majordomo, Garr");
}

TEST(DcFinalSweepTest, ARaidArmedAgainKeepsItsPassedBossesAndNothingElse)
{
    std::vector<DungeonBossInfo> bosses = Core();
    DungeonBossInfo summons = Boss(900001, 9);
    summons.kind = DungeonAnchorKind::Objective;
    bosses.push_back(summons);
    // The last number is the latch of an event, which is no row of the list at all.
    std::unordered_set<uint32> passed{GARR, 900001, 777777};
    DcFinalSweep::KeepPassedBosses(passed, bosses);
    EXPECT_EQ(passed, (std::unordered_set<uint32>{GARR}));
}

TEST(DcFinalSweepTest, OnceTheNeededAreDeadTheShutOneIsSweptLikeAnyOther)
{
    DcFinalSweep::State st;
    auto const d = RunSweep(Core(), Mask({0, 3, 5}), st);
    ASSERT_EQ(d.outcome, DcFinalSweep::Outcome::Sweep);
    EXPECT_EQ(d.target, MAJORDOMO);
}
