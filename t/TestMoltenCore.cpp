/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "gtest/gtest.h"

#include <algorithm>
#include <vector>

#include "Ai/Dungeon/DungeonClear/Data/DungeonEventRegistry.h"
#include "Ai/Dungeon/DungeonClear/Overrides/BossRosterRegistry.h"
#include "Ai/Dungeon/DungeonClear/Util/DcDifficulty.h"

// Molten Core (map 409) — raid-support Plan E1 data. The eight statics derive
// from BossSpawnIndex at runtime; these tests pin the authored finale: the two
// script-summoned bosses and the Ragnaros summon event.

namespace
{
    constexpr uint32 kMap = 409;

    std::vector<DungeonBossInfo> Statics()
    {
        // Stand-ins for the eight derived kill-credit bosses (bits 0-7).
        std::vector<DungeonBossInfo> base;
        uint32 const entries[] = {12118, 11982, 12259, 12057, 12264, 12056, 12098, 11988};
        for (uint32 i = 0; i < 8; ++i)
        {
            DungeonBossInfo b;
            b.entry = entries[i];
            b.encounterIndex = i;
            b.mapId = kMap;
            base.push_back(b);
        }
        return base;
    }
}

TEST(DcMoltenCoreTest, RosterAppendsTheFinaleInOrder)
{
    auto const out =
        BossRosterRegistry::Apply(kMap, DcDiffKey::Raid(0), Statics());
    ASSERT_EQ(out.size(), 11u);

    // The eight statics keep their derived order...
    for (uint32 i = 0; i < 8; ++i)
        EXPECT_EQ(out[i].encounterIndex, i) << i;

    // ...then Majordomo, the summon objective, and Ragnaros.
    EXPECT_EQ(out[8].entry, 12018u);
    EXPECT_EQ(out[8].kind, DungeonAnchorKind::Boss);
    EXPECT_EQ(out[8].doneBossStateIndex, 8);
    // Boss-state completion parks the encounterIndex out of mask range so no
    // static boss's bit can ever be misread as theirs.
    EXPECT_GE(out[8].encounterIndex, 32u);

    EXPECT_EQ(out[9].kind, DungeonAnchorKind::Objective);
    EXPECT_EQ(out[9].eventId, 1u);
    EXPECT_EQ(out[9].gateEntry, 11502u);  // a live Ragnaros satisfies it

    EXPECT_EQ(out[10].entry, 11502u);
    EXPECT_EQ(out[10].kind, DungeonAnchorKind::Boss);
    EXPECT_EQ(out[10].doneBossStateIndex, 9);
    EXPECT_GE(out[10].encounterIndex, 32u);
}

// CheckMajordomoExecutus in the core's instance script asks for every boss before him
// except Lucifron, and Ragnaros is reached through him.
TEST(DcMoltenCoreTest, TheFinaleNeedsTheSevenAndNotLucifron)
{
    auto const out = BossRosterRegistry::Apply(kMap, DcDiffKey::Raid(0), Statics());
    ASSERT_EQ(out.size(), 11u);
    for (uint32 i = 0; i < 8; ++i)
        EXPECT_TRUE(out[i].needsDead.empty()) << i;
    for (uint32 i = 8; i < 11; ++i)
    {
        std::vector<uint32> const& needs = out[i].needsDead;
        EXPECT_EQ(needs.size(), 7u) << i;
        for (uint32 boss = 0; boss < 8; ++boss)
            EXPECT_EQ(std::count(needs.begin(), needs.end(), out[boss].entry),
                      out[boss].entry == 12118u ? 0 : 1)
                << i << " " << boss;
    }
}

TEST(DcMoltenCoreTest, SummonRagnarosEventShape)
{
    DungeonEvent const* ev = DungeonEventRegistry::Find(kMap, 1);
    ASSERT_NE(ev, nullptr);
    EXPECT_EQ(ev->activation, EventActivation::Anchored);
    EXPECT_TRUE(ev->required);

    ASSERT_EQ(ev->steps.size(), 4u);
    EventStep const& gather = ev->steps[0];
    EXPECT_EQ(gather.kind, EventStepKind::Wait);
    EXPECT_EQ(gather.gatherPct, 80u);
    EXPECT_GT(gather.gatherYards, 0.0f);
    // Its own end comes before the step's timeout, which would fail the event.
    EXPECT_GT(gather.timeoutMs, gather.durationMs);

    EXPECT_EQ(ev->steps[1].kind, EventStepKind::Wait);
    EXPECT_EQ(ev->steps[1].gatherPct, 0u);

    EventStep const& gossip = ev->steps[2];
    EXPECT_EQ(gossip.kind, EventStepKind::Gossip);
    EXPECT_EQ(gossip.creatureEntry, 12018u);
    EXPECT_EQ(gossip.gossipOption, 0);
    // Re-entry with Ragnaros already summoned has no gossip Majordomo — skip.
    EXPECT_TRUE(gossip.skipIfMissing);
    EXPECT_EQ(gossip.skipDoneBossSlot, 9);
    EXPECT_EQ(gossip.skipDoneEntry, 11502u);

    EventStep const& wait = ev->steps[3];
    EXPECT_EQ(wait.kind, EventStepKind::WaitForSpawn);
    EXPECT_EQ(wait.creatureEntry, 11502u);
    EXPECT_TRUE(wait.wantAlive);
    // Must outlast the ~48s scripted intro.
    EXPECT_GE(wait.timeoutMs, 60000u);

    // Gathering, dwell and the intro (about 78s from the gossip to the fight) together
    // stay under five minutes without a step.
    EXPECT_LT(gather.durationMs + ev->steps[1].durationMs + 78000u, 300000u);
}

// Who stands outside counts as missing: the share is of the whole raid, not of who is in.
TEST(DcMoltenCoreTest, RagnarosIsNotSummonedByAHandful)
{
    EXPECT_FALSE(DecideGathered(17, 40, 80));
    EXPECT_FALSE(DecideGathered(31, 40, 80));
    EXPECT_TRUE(DecideGathered(32, 40, 80));
    EXPECT_TRUE(DecideGathered(40, 40, 80));
    // A raid of ten, and a leader with no group at all.
    EXPECT_FALSE(DecideGathered(7, 10, 80));
    EXPECT_TRUE(DecideGathered(8, 10, 80));
    EXPECT_TRUE(DecideGathered(0, 0, 80));
}

TEST(DcMoltenCoreTest, GossipSkipWaitsForMajordomoUnlessRagnarosSummoned)
{
    // Majordomo not in scan, Ragnaros not summoned: keep waiting.
    EXPECT_FALSE(DecideGossipSkipWhenMissing(true, false, 9, 0, false));
    // Slot done or Ragnaros live: skip.
    EXPECT_TRUE(DecideGossipSkipWhenMissing(true, false, 9, 3, false));
    EXPECT_TRUE(DecideGossipSkipWhenMissing(true, false, 9, 0, true));
    // Legacy rows (Zul'Farrak helper, Old Hillsbrad) keep distance-based skipping.
    EXPECT_TRUE(DecideGossipSkipWhenMissing(true, false, -1, 0, false));
    EXPECT_FALSE(DecideGossipSkipWhenMissing(true, true, -1, 0, false));
    EXPECT_FALSE(DecideGossipSkipWhenMissing(false, false, -1, 0, false));
}
