/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

// The wander mute (DcWanderMuteDecision.h), and a rest between pulls played through it:
// a follower that carries `new rpg` must still stand with its party when the pause ends.

#include "Ai/Dungeon/DungeonClear/Util/DcWanderMuteDecision.h"
#include "DcSourceScan.h"
#include "gtest/gtest.h"

#include <string>
#include <vector>

using DcWanderMute::Mutes;
using DcWanderMute::Run;

namespace
{
    struct Rung
    {
        std::string name;
        float relevance;
        float step;  // yards from the party this action takes the bot
    };

    // A follower's non-combat rungs during a rest, stock relevances.
    std::vector<Rung> const RestRungs = {
        {"new rpg status update", 11.0f, 0.0f},
        {"new rpg wander npc", 3.0f, 7.0f},
        {"follow", 1.0f, 0.0f},
    };

    float DistanceAfterRest(Run run, int ticks)
    {
        float away = 0.0f;
        for (int i = 0; i < ticks; ++i)
            for (Rung const& rung : RestRungs)
                if (!Mutes(rung.name, run))
                    away += rung.step;
        return away;
    }
}  // namespace

TEST(DcWanderMuteTest, AFollowerStaysWithThePartyThroughAPausedRest)
{
    EXPECT_FLOAT_EQ(DistanceAfterRest(Run::Paused, 60), 0.0f);
    // With no run it is a free bot, and does wander.
    EXPECT_GT(DistanceAfterRest(Run::Off, 60), 100.0f);
}

TEST(DcWanderMuteTest, WanderingAndSelfPullsAreMutedActiveAndPaused)
{
    for (char const* name :
         {"new rpg wander npc", "new rpg status update", "new rpg go grind", "rpg", "grind", "travel",
          "choose travel target", "attack anything", "move random", "pull start", "pull action", "reach pull"})
    {
        EXPECT_TRUE(Mutes(name, Run::Active)) << name;
        EXPECT_TRUE(Mutes(name, Run::Paused)) << name;
        EXPECT_FALSE(Mutes(name, Run::Off)) << name;
    }
}

TEST(DcWanderMuteTest, RestLootFollowAndDefenceStayFree)
{
    for (char const* name : {"food", "drink", "loot", "open loot", "follow", "dungeon clear follow tank",
                             "dps assist", "tank assist", "flee", "heal", "resurrect", "melee"})
    {
        EXPECT_FALSE(Mutes(name, Run::Active)) << name;
        EXPECT_FALSE(Mutes(name, Run::Paused)) << name;
    }
}

TEST(DcWanderMuteTest, ThePauseOnlyCountsWhileTheRunIsOn)
{
    EXPECT_EQ(DcWanderMute::RunOf(true, true), Run::Paused);
    EXPECT_EQ(DcWanderMute::RunOf(true, false), Run::Active);
    EXPECT_EQ(DcWanderMute::RunOf(false, true), Run::Off);
    EXPECT_EQ(DcWanderMute::RunOf(false, false), Run::Off);
}

// The kernel is worth nothing if the multiplier asks it about the bot's own flag only:
// a follower never sets `enabled`, so its run is read from the run's owner, and before
// the leader-only gate returns.
TEST(DcWanderMuteTest, TheMultiplierReadsAFollowersRunFromItsOwner)
{
    std::string const src = DcSourceScan::StripComments(DcSourceScan::ReadFile(
        DcSourceScan::ModuleSrc() / "Ai/Dungeon/DungeonClear/Multiplier/DungeonClearMultiplier.cpp"));
    std::size_t const owner = src.find("Player* const owner = DcLeaderSignal::FindRunOwner(bot);");
    std::size_t const mute = src.find("DcWanderMute::Mutes(name, DcWanderMute::RunOf(");
    std::size_t const leaderOnly = src.find("if (!enabled)");
    ASSERT_NE(owner, std::string::npos);
    ASSERT_NE(mute, std::string::npos);
    ASSERT_NE(leaderOnly, std::string::npos);
    EXPECT_LT(owner, mute);
    EXPECT_LT(mute, leaderOnly);
}
