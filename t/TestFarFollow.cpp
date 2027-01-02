/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "gtest/gtest.h"

#include <cmath>
#include <string>
#include <vector>

#include "DcFarFollow.h"
#include "DcSourceScan.h"

namespace
{
    struct Spot
    {
        float x;
        float y;
        float z;
    };

    // A straight way east, a point every four yards.
    std::vector<Spot> East(int points)
    {
        std::vector<Spot> way;
        for (int i = 0; i < points; ++i)
            way.push_back({4.0f * i, 0.0f, 0.0f});
        return way;
    }
}

TEST(DcFarFollowTest, OnlyARaiderPastSightWalksTheWay)
{
    EXPECT_TRUE(DcFarFollow::WalksTheWay(true, 505.0f, 75.0f));
    EXPECT_TRUE(DcFarFollow::WalksTheWay(true, 75.0f, 75.0f));
    EXPECT_FALSE(DcFarFollow::WalksTheWay(true, 74.0f, 75.0f));
    EXPECT_FALSE(DcFarFollow::WalksTheWay(false, 505.0f, 75.0f));
}

TEST(DcFarFollowTest, OneGlideIsAPartOfALongWay)
{
    auto const glide = DcFarFollow::Glide(East(200), {});
    ASSERT_EQ(glide.size(), 16u);
    EXPECT_FLOAT_EQ(glide.back().x, DcFarFollow::kGlideYards);
    EXPECT_FLOAT_EQ(glide.front().x, 0.0f);
}

TEST(DcFarFollowTest, AShortWayIsWalkedToItsEnd)
{
    EXPECT_EQ(DcFarFollow::Glide(East(5), {}).size(), 5u);
    EXPECT_TRUE(DcFarFollow::Glide(std::vector<Spot>{}, {}).empty());
}

TEST(DcFarFollowTest, TheGlideEndsBeforeACreatureWouldNotice)
{
    // It notices at 24 yards and stands 10 yards beside the way, 50 yards on.
    auto const glide = DcFarFollow::Glide(East(200), {{50.0f, 10.0f, 0.0f, 24.0f}});
    ASSERT_GE(glide.size(), 2u);
    EXPECT_GT(std::hypot(50.0f - glide.back().x, 10.0f), 24.0f);
    // And the next point would have been noticed.
    EXPECT_LE(std::hypot(50.0f - (glide.back().x + 4.0f), 10.0f), 24.0f);
}

TEST(DcFarFollowTest, ACreatureTooFarBesideTheWayHoldsNobody)
{
    EXPECT_EQ(DcFarFollow::Glide(East(200), {{30.0f, 25.5f, 0.0f, 24.0f}}).size(), 16u);
}

TEST(DcFarFollowTest, HeightCounts)
{
    // Ten yards lower it still notices; thirty yards lower it does not.
    EXPECT_LT(DcFarFollow::Glide(East(200), {{50.0f, 0.0f, -10.0f, 24.0f}}).size(), 16u);
    EXPECT_EQ(DcFarFollow::Glide(East(200), {{50.0f, 0.0f, -30.0f, 24.0f}}).size(), 16u);
}

TEST(DcFarFollowTest, BesideTheCreatureItStands)
{
    EXPECT_EQ(DcFarFollow::Glide(East(200), {{26.0f, 0.0f, 0.0f, 24.0f}}).size(), 1u);
}

TEST(DcFarFollowTest, WhoIsNoticedAlreadyWalksOn)
{
    EXPECT_EQ(DcFarFollow::Glide(East(200), {{10.0f, 0.0f, 0.0f, 24.0f}}).size(), 16u);
}

TEST(DcFarFollowTest, WhoHadToWaitLooksLessOften)
{
    EXPECT_EQ(DcFarFollow::LookAgainMs(false), 2000u);
    EXPECT_EQ(DcFarFollow::LookAgainMs(true), 10000u);
    std::string const src = DcSourceScan::StripComments(DcSourceScan::ReadFile(
        DcSourceScan::ModuleSrc() / "Ai/Dungeon/DungeonClear/Action/DcFollowerActions.cpp"));
    EXPECT_FALSE(DcSourceScan::CallOffsets(src, "LookAgainMs").empty());
    EXPECT_NE(src.find("waited = true;"), std::string::npos);
}

// The rung asks before any branch that measures against the leader's own trail,
// and never teleports.
TEST(DcFarFollowTest, TheFollowRungWalksTheWayBeforeItsOtherBranches)
{
    std::string const src = DcSourceScan::StripComments(DcSourceScan::ReadFile(
        DcSourceScan::ModuleSrc() / "Ai/Dungeon/DungeonClear/Action/DcFollowerActions.cpp"));
    std::size_t const rung = src.find("DungeonClearFollowTankAction::Execute");
    ASSERT_NE(rung, std::string::npos);
    std::size_t const far = src.find("DcFarFollow::WalksTheWay", rung);
    std::size_t const scout = src.find("IsLeaderDynamicScouting", rung);
    std::size_t const transit = src.find("StandDownForTransit(bot)", rung);
    ASSERT_NE(far, std::string::npos);
    EXPECT_LT(transit, far);
    EXPECT_LT(far, scout);
    EXPECT_NE(src.find("LongRangePathfinder::Build"), std::string::npos);
    EXPECT_TRUE(DcSourceScan::CallOffsets(src, "TeleportTo").empty());
}
