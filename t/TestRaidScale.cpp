/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "gtest/gtest.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "Ai/Dungeon/DungeonClear/Util/DcFormation.h"
#include "DcSourceScan.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRezDecision.h"

// Raid-scale kernels (raid-support plan, Plan B): the parallel rez pairing,
// the wipe-fraction verdict + entrance-regroup outcome, and the formation ring
// geometry.

namespace
{
    DcRezDecision::Member Mk(bool dead, bool rezClass, bool healer, bool tank,
                             bool isBot = true)
    {
        DcRezDecision::Member m;
        m.isDead = dead;
        m.canRezClass = rezClass;
        m.isHealerRole = healer;
        m.isTankRole = tank;
        m.isBot = isBot;
        return m;
    }
}

// --- PickPairs -------------------------------------------------------------

TEST(DcRaidRezTest, PairsAreDeterministicAndDistinct)
{
    // idx0 living healer-rezzer, idx1 living non-healer rezzer, idx2 dead tank,
    // idx3 dead healer, idx4 dead dps.
    std::vector<DcRezDecision::Member> members{
        Mk(false, true, true, false),
        Mk(false, true, false, false),
        Mk(true, false, false, true),
        Mk(true, true, true, false),
        Mk(true, false, false, false),
    };
    auto const pairs = DcRezDecision::PickPairs(members);
    // Two rezzers -> two pairs; targets healer-first then tank; rezzers
    // healer-first.
    ASSERT_EQ(pairs.size(), 2u);
    EXPECT_EQ(pairs[0].first, 0);
    EXPECT_EQ(pairs[0].second, 3);  // dead healer first
    EXPECT_EQ(pairs[1].first, 1);
    EXPECT_EQ(pairs[1].second, 2);  // dead tank second
}

TEST(DcRaidRezTest, PairsMatchSingleElection)
{
    std::vector<DcRezDecision::Member> members{
        Mk(false, true, false, false),   // non-healer rezzer
        Mk(true, false, false, false),   // dead dps
        Mk(false, true, true, false),    // healer rezzer — must lead
    };
    DcRezDecision::Inputs in;
    in.nowMs = 1000;
    auto const r = DcRezDecision::Decide(in, members);
    ASSERT_EQ(r.outcome, DcRezDecision::Outcome::Hold);
    ASSERT_EQ(r.reason, DcRezDecision::Reason::Recovering);
    ASSERT_FALSE(r.pairs.empty());
    EXPECT_EQ(r.pairs[0].first, r.rezzerIdx);
    EXPECT_EQ(r.pairs[0].second, r.targetIdx);
    EXPECT_EQ(r.rezzerIdx, 2);
}

TEST(DcRaidRezTest, LeftoverCorpsesStayUnpaired)
{
    std::vector<DcRezDecision::Member> members{
        Mk(false, true, false, false),
        Mk(true, false, false, false),
        Mk(true, false, false, false),
        Mk(true, false, false, false),
    };
    auto const pairs = DcRezDecision::PickPairs(members);
    ASSERT_EQ(pairs.size(), 1u);  // one rezzer, one wave at a time
}

TEST(DcRaidRezTest, HumansAreNeverPairedAsRezzers)
{
    std::vector<DcRezDecision::Member> members{
        Mk(false, true, true, false, /*isBot*/ false),  // human healer
        Mk(true, false, false, false),
    };
    EXPECT_TRUE(DcRezDecision::PickPairs(members).empty());
}

// --- Wipe fraction + Regroup ----------------------------------------------

TEST(DcRaidRezTest, FullWipeStillDisablesWithoutRegroupFlag)
{
    std::vector<DcRezDecision::Member> members{
        Mk(true, true, true, false), Mk(true, false, false, true)};
    DcRezDecision::Inputs in;
    in.nowMs = 1000;
    auto const r = DcRezDecision::Decide(in, members);
    EXPECT_EQ(r.outcome, DcRezDecision::Outcome::Disable);
    EXPECT_EQ(r.reason, DcRezDecision::Reason::Wipe);
}

TEST(DcRaidRezTest, FullWipeRegroupsWhenAsked)
{
    std::vector<DcRezDecision::Member> members{
        Mk(true, true, true, false), Mk(true, false, false, true)};
    DcRezDecision::Inputs in;
    in.nowMs = 1000;
    in.regroupOnWipe = true;
    auto const r = DcRezDecision::Decide(in, members);
    EXPECT_EQ(r.outcome, DcRezDecision::Outcome::Regroup);
    EXPECT_EQ(r.reason, DcRezDecision::Reason::Wipe);
}

TEST(DcRaidRezTest, FractionWipeFiresWithSurvivorsQuiet)
{
    // 9 of 10 dead (90%), nobody engaged, fraction 90 -> wipe, even though a
    // rez-class survivor exists.
    std::vector<DcRezDecision::Member> members;
    for (int i = 0; i < 9; ++i)
        members.push_back(Mk(true, false, false, false));
    members.push_back(Mk(false, true, true, false));
    DcRezDecision::Inputs in;
    in.nowMs = 1000;
    in.wipeFractionPct = 90;
    in.regroupOnWipe = true;
    auto const r = DcRezDecision::Decide(in, members);
    EXPECT_EQ(r.outcome, DcRezDecision::Outcome::Regroup);
    EXPECT_EQ(r.reason, DcRezDecision::Reason::Wipe);
}

TEST(DcRaidRezTest, EngagementHoldsTheFractionVerdictOpen)
{
    std::vector<DcRezDecision::Member> members;
    for (int i = 0; i < 9; ++i)
        members.push_back(Mk(true, false, false, false));
    members.push_back(Mk(false, true, true, false));
    DcRezDecision::Inputs in;
    in.nowMs = 1000;
    in.wipeFractionPct = 90;
    in.regroupOnWipe = true;
    in.partyEngaged = true;  // last survivor still fighting
    auto const r = DcRezDecision::Decide(in, members);
    EXPECT_NE(r.reason, DcRezDecision::Reason::Wipe);
    EXPECT_EQ(r.outcome, DcRezDecision::Outcome::Hold);
}

TEST(DcRaidRezTest, DungeonDefaultKeepsLiteralWipeSemantics)
{
    // Default fraction 100: 4 of 5 dead with a survivor is a recovery, exactly
    // as before the raid axis existed.
    std::vector<DcRezDecision::Member> members;
    for (int i = 0; i < 4; ++i)
        members.push_back(Mk(true, false, false, false));
    members.push_back(Mk(false, true, true, false));
    DcRezDecision::Inputs in;
    in.nowMs = 1000;
    auto const r = DcRezDecision::Decide(in, members);
    EXPECT_EQ(r.outcome, DcRezDecision::Outcome::Hold);
    EXPECT_EQ(r.reason, DcRezDecision::Reason::Recovering);
}

// --- Who may regroup a raid wipe (quadseven/mod-overseer#640) -------------

TEST(DcRaidRezTest, OnlyTheTestHarnessRegroupsARaidWipe)
{
    EXPECT_TRUE(DcRezDecision::RegroupOnRaidWipe(/*raidMap*/ true, /*harness*/ true));
    EXPECT_FALSE(DcRezDecision::RegroupOnRaidWipe(true, false));
    EXPECT_FALSE(DcRezDecision::RegroupOnRaidWipe(false, true));
    EXPECT_FALSE(DcRezDecision::RegroupOnRaidWipe(false, false));
}

TEST(DcRaidRezTest, ALiveRaidWipeDisablesInsteadOfReviving)
{
    // 36 of 40 dead and nobody fighting: the raid wiped. A live raid (not the
    // harness's) gets the ordinary disable, never the revive-and-teleport.
    std::vector<DcRezDecision::Member> members;
    for (int i = 0; i < 36; ++i)
        members.push_back(Mk(true, false, false, false));
    for (int i = 0; i < 4; ++i)
        members.push_back(Mk(false, true, true, false));
    DcRezDecision::Inputs in;
    in.nowMs = 1000;
    in.wipeFractionPct = 90;
    in.regroupOnWipe = DcRezDecision::RegroupOnRaidWipe(true, false);
    auto const r = DcRezDecision::Decide(in, members);
    EXPECT_EQ(r.outcome, DcRezDecision::Outcome::Disable);
    EXPECT_EQ(r.reason, DcRezDecision::Reason::Wipe);

    in.regroupOnWipe = DcRezDecision::RegroupOnRaidWipe(true, true);
    EXPECT_EQ(DcRezDecision::Decide(in, members).outcome, DcRezDecision::Outcome::Regroup);
}

// --- Formation geometry ----------------------------------------------------

TEST(DcFormationTest, PartyFollowSeatsStandApart)
{
    // Four followers on the 5-man ring: every pair clears the slot spacing,
    // which the old GUID fan at 1.5yd could not.
    for (uint32 a = 0; a < 4; ++a)
    {
        for (uint32 b = a + 1; b < 4; ++b)
        {
            float const r = DcFormation::kPartyFollowRadiusYd;
            float const ax = r * std::cos(DcFormation::PartyFollowAngle(a));
            float const ay = r * std::sin(DcFormation::PartyFollowAngle(a));
            float const bx = r * std::cos(DcFormation::PartyFollowAngle(b));
            float const by = r * std::sin(DcFormation::PartyFollowAngle(b));
            EXPECT_GE(std::hypot(ax - bx, ay - by), DcFormation::kSlotSpacingYd);
        }
    }
}

TEST(DcFormationTest, PartyFollowUsesNumberedSeats)
{
    std::string const src = DcSourceScan::StripComments(DcSourceScan::ReadFile(
        DcSourceScan::ModuleSrc() / "Ai/Dungeon/DungeonClear/Action/DcFollowerActions.cpp"));
    EXPECT_FALSE(DcSourceScan::CallOffsets(src, "PartyFollowAngle").empty());
    EXPECT_NE(src.find("DcFormation::kPartyFollowRadiusYd"), std::string::npos);
}

TEST(DcFormationTest, RingRadiusFloorsAndGrows)
{
    // Small parties keep the tight base circle (3 members need ~1.2yd of ring;
    // the 1.5 floor wins)...
    EXPECT_FLOAT_EQ(DcFormation::RingRadius(3, 1.5f), 1.5f);
    // ...and the ring grows once the circumference demands it.
    float const r25 = DcFormation::RingRadius(25, 1.5f);
    EXPECT_GT(r25, 5.0f);
    EXPECT_GE(DcFormation::RingRadius(40, 1.5f), r25);
}

TEST(DcFormationTest, RoleRingsStayConcentric)
{
    auto const rings = DcFormation::ComputeRoleRings(10, 20, 8);
    EXPECT_GE(rings.ranged, rings.melee + DcFormation::kRingGapYd);
    EXPECT_GE(rings.healer, rings.ranged + DcFormation::kRingGapYd);
    // The crowded ranged ring must be big enough for its own population too.
    EXPECT_GE(rings.ranged, DcFormation::RingRadius(20, 0.0f));
}

TEST(DcFormationTest, SlotOffsetIsDeterministicAndBounded)
{
    auto const a1 = DcFormation::SlotOffset(1234, 5.0f);
    auto const a2 = DcFormation::SlotOffset(1234, 5.0f);
    EXPECT_FLOAT_EQ(a1.dx, a2.dx);
    EXPECT_FLOAT_EQ(a1.dy, a2.dy);
    float const r = std::sqrt(a1.dx * a1.dx + a1.dy * a1.dy);
    EXPECT_GE(r, 5.0f - 0.001f);
    EXPECT_LE(r, 6.0f + 0.001f);  // ring + up to 1yd variance
}

// --- the ring beside a crowd -------------------------------------------------
//
// Molten Core, forty: three packs of ten imps stand beside the road and come as one.
// The leader waited 28 yards from them, where nothing sees him. A raid's ring is 16
// yards wide, so a member stood 12 yards beside him, inside their aggro range, and all
// thirty came: 39 of 40 dead.
namespace
{
    std::vector<DcFormation::CrowdSpot> const kThirtyImps{
        {1026.3f, -889.1f, -160.9f, 3u, true},
        {1026.4f, -900.4f, -161.5f, 3u, true},
        {1026.6f, -906.9f, -161.8f, 3u, true},
        {1027.2f, -893.9f, -161.1f, 3u, true},
        {1031.9f, -903.1f, -160.3f, 3u, true},
        {1032.4f, -907.0f, -160.4f, 3u, true},
        {1033.4f, -886.8f, -159.6f, 3u, true},
        {1033.9f, -897.3f, -159.9f, 3u, true},
        {1034.5f, -891.5f, -159.6f, 3u, true},
        {1037.9f, -907.4f, -159.6f, 3u, true},
        {1040.0f, -891.3f, -158.9f, 3u, true},
        {1040.8f, -898.0f, -159.1f, 3u, true},
        {1042.8f, -895.1f, -158.6f, 3u, true},
        {1042.8f, -888.8f, -157.8f, 3u, true},
        {1044.4f, -899.3f, -158.8f, 3u, true},
        {1045.7f, -892.6f, -157.8f, 3u, true},
        {1046.8f, -889.5f, -157.3f, 3u, true},
        {1051.9f, -887.6f, -156.1f, 3u, true},
        {1052.1f, -895.1f, -158.4f, 3u, true},
        {1052.2f, -890.2f, -156.9f, 3u, true},
        {1060.1f, -893.9f, -157.3f, 3u, true},
        {1061.7f, -890.3f, -156.4f, 3u, true},
        {1061.8f, -900.1f, -159.1f, 3u, true},
        {1063.4f, -897.7f, -158.1f, 3u, true},
        {1063.9f, -893.5f, -157.0f, 3u, true},
        {1067.2f, -891.5f, -156.5f, 3u, true},
        {1068.9f, -900.1f, -158.2f, 3u, true},
        {1069.0f, -895.0f, -157.0f, 3u, true},
        {1069.8f, -892.0f, -156.3f, 3u, true},
        {1073.9f, -896.3f, -156.8f, 3u, true},
    };

    float NearestTo(float x, float y, float z)
    {
        float best = 1000.0f;
        for (DcFormation::CrowdSpot const& s : kThirtyImps)
            best = std::min(best, std::hypot(std::hypot(s.x - x, s.y - y), s.z - z));
        return best;
    }
}

TEST(DcRingBesideCrowdTest, NobodyOfTheRingStandsWhereTheCrowdSeesHim)
{
    float const wide = DcFormation::RingRadius(40, 6.0f);
    EXPECT_GT(wide, 15.0f);
    // The leader's place on the road, and the camp of the pull that was being formed.
    float const places[2][3] = {{998.6f, -881.0f, -166.6f}, {1007.5f, -871.7f, -165.2f}};
    for (auto const& at : places)
    {
        float const near = NearestTo(at[0], at[1], at[2]);
        EXPECT_LT(near - wide, 20.0f);  // the old ring reached into their sight
        float const ring = DcFormation::RingBesideCrowd(kThirtyImps, at[0], at[1], at[2], wide);
        EXPECT_LE(ring, DcFormation::kRaidTightRingYd);
        // Notice range grows a yard a level, and the imps are up to two levels above the
        // raid: 22 yards. A follower stands his own reach outside the ring, 1.5 yards, and
        // his ring may be half a yard old.
        EXPECT_GT(near - (ring + 1.5f + 0.5f), 22.0f);
    }
}

TEST(DcRingBesideCrowdTest, TheNearerTheCrowdTheTighterTheRing)
{
    // 28.9 yards off: the tight ring stands clear as it is.
    EXPECT_FLOAT_EQ(DcFormation::RingBesideCrowd(kThirtyImps, 998.6f, -881.0f, -166.6f, 16.0f),
                    DcFormation::kRaidTightRingYd);
    // Too near for any ring: they stand on the place itself, never on a ring below zero.
    EXPECT_FLOAT_EQ(DcFormation::RingBesideCrowd(kThirtyImps, 1010.0f, -886.0f, -163.0f, 16.0f),
                    DcFormation::kRaidLeastRingYd);
}

TEST(DcRingBesideCrowdTest, ARingDrawnInIsFollowedAtOnce)
{
    EXPECT_TRUE(DcFormation::FollowRingIsOld(0.0f, 16.0f));   // none ordered yet
    EXPECT_TRUE(DcFormation::FollowRingIsOld(16.0f, 4.0f));
    EXPECT_TRUE(DcFormation::FollowRingIsOld(4.0f, 2.5f));    // the leader walks nearer
    EXPECT_FALSE(DcFormation::FollowRingIsOld(16.0f, 15.6f)); // one member left
    EXPECT_FALSE(DcFormation::FollowRingIsOld(2.5f, 4.0f));
    EXPECT_TRUE(DcFormation::FollowRingIsOld(4.0f, 16.0f));
}

TEST(DcRingBesideCrowdTest, TheRingIsWideAgainOnceTheCrowdIsFarEnough)
{
    // 60 yards west of the nearest imp: the whole ring stands clear.
    EXPECT_FLOAT_EQ(DcFormation::RingBesideCrowd(kThirtyImps, 966.0f, -890.0f, -170.0f, 16.0f), 16.0f);
    EXPECT_FLOAT_EQ(DcFormation::RingBesideCrowd({}, 998.6f, -881.0f, -166.6f, 16.0f), 16.0f);
}

TEST(DcRingBesideCrowdTest, OnePackUnderTheBoundLeavesTheRingAlone)
{
    std::vector<DcFormation::CrowdSpot> const ten(kThirtyImps.begin(), kThirtyImps.begin() + 10);
    EXPECT_FLOAT_EQ(DcFormation::RingBesideCrowd(ten, 998.6f, -881.0f, -166.6f, 16.0f), 16.0f);
}

TEST(DcRingBesideCrowdTest, ACrowdOnAnotherFloorDoesNotCount)
{
    EXPECT_FLOAT_EQ(DcFormation::RingBesideCrowd(kThirtyImps, 998.6f, -881.0f, -120.0f, 16.0f), 16.0f);
}

// A patrol that walks past must not move forty members in and out while they drink.
TEST(DcRingBesideCrowdTest, WalkersAreNoCrowdToStandClearOf)
{
    std::vector<DcFormation::CrowdSpot> walking = kThirtyImps;
    for (DcFormation::CrowdSpot& s : walking)
        s.stands = false;
    EXPECT_FLOAT_EQ(DcFormation::RingBesideCrowd(walking, 998.6f, -881.0f, -166.6f, 16.0f), 16.0f);
}

TEST(DcRingBesideCrowdTest, ARingThatIsTightAlreadyIsNotWidened)
{
    EXPECT_FLOAT_EQ(DcFormation::RingBesideCrowd(kThirtyImps, 998.6f, -881.0f, -166.6f, 2.0f), 2.0f);
}

// The pack in the hollow, the camp its pull took, and the imp up the slope beside it.
TEST(DcRingBesideCrowdTest, ARaidsCampSeesThePackUpTheSlope)
{
    float const hollow = -171.9f, camp = -165.2f, imp = -160.9f, level = 5.0f;
    EXPECT_TRUE(DcFormation::OnCampFloor(true, imp, hollow, camp, level));
    EXPECT_FALSE(DcFormation::OnCampFloor(true, imp, hollow, imp - 20.0f, level));
    // Five go by the pulled pack's floor, as before.
    EXPECT_FALSE(DcFormation::OnCampFloor(false, imp, hollow, camp, level));
    EXPECT_TRUE(DcFormation::OnCampFloor(false, hollow + 4.0f, hollow, camp, level));
}

TEST(DcRingBesideCrowdTest, ARaidsCampLeavesRoomForItsRing)
{
    float const setting = 25.0f;
    EXPECT_FLOAT_EQ(DcFormation::CampClearOf(false, setting), setting);
    float const raid = DcFormation::CampClearOf(true, setting);
    EXPECT_GT(raid, std::hypot(1026.3f - 1007.5f, -889.1f + 871.7f));  // that camp is refused
    EXPECT_GE(raid - DcFormation::kRaidTightRingYd - 1.0f, DcFormation::kRaidOutOfSightYd);
    EXPECT_FLOAT_EQ(DcFormation::CampClearOf(true, 40.0f), 40.0f);
}

// No camp is clear enough: 26 yards from the next pack, then 10 further back.
TEST(DcRingBesideCrowdTest, ARaidsLastCampIsTheClearestAndNotTheFarthest)
{
    float const half = 12.5f;
    EXPECT_FALSE(DcFormation::BetterLastCamp(true, 30.0f, 10.0f, 26.0f, 26.0f, half));
    EXPECT_TRUE(DcFormation::BetterLastCamp(true, 30.0f, 27.0f, 26.0f, 26.0f, half));
    EXPECT_TRUE(DcFormation::BetterLastCamp(true, 30.0f, 26.0f, 26.0f, 26.0f, half));  // equal
    // Too near the pull is no camp, however clear: the first that is far enough wins.
    EXPECT_TRUE(DcFormation::BetterLastCamp(true, 14.0f, 10.0f, 8.0f, 40.0f, half));
    EXPECT_FALSE(DcFormation::BetterLastCamp(true, 8.0f, 40.0f, 14.0f, 10.0f, half));
    EXPECT_TRUE(DcFormation::BetterLastCamp(true, 14.0f, 10.0f, -1.0f, 1000.0f, half));
    // Five take the farthest, as before.
    EXPECT_TRUE(DcFormation::BetterLastCamp(false, 30.0f, 10.0f, 26.0f, 26.0f, half));
}

// The head glued on the way back, 11 yards short of that camp and nearer to the imps.
TEST(DcRingBesideCrowdTest, ARaidDoesNotStopShortBesideACrowd)
{
    float const need = DcFormation::CampClearOf(true, 25.0f);
    float const camp = DcFormation::ClearOfCrowd(kThirtyImps, 1007.5f, -871.7f, -165.2f);
    float const here = DcFormation::ClearOfCrowd(kThirtyImps, 1014.0f, -881.0f, -166.0f);
    EXPECT_LT(here, 20.0f);
    EXPECT_LT(camp, need);  // the camp is tight itself, and still the better place
    EXPECT_FALSE(DcFormation::MayStopShort(true, here, camp, need));
    // No worse than the camp, or clear enough by itself: it stops, as in the open.
    EXPECT_TRUE(DcFormation::MayStopShort(true, camp, camp, need));
    EXPECT_TRUE(DcFormation::MayStopShort(true, need, need + 30.0f, need));
    float const open = DcFormation::ClearOfCrowd({}, 1014.0f, -881.0f, -166.0f);
    EXPECT_TRUE(DcFormation::MayStopShort(true, open, open, need));
    // Five stop where the pack is glued, as before.
    EXPECT_TRUE(DcFormation::MayStopShort(false, here, camp, need));
}

TEST(DcRingBesideCrowdTest, ACrowdOnAnotherFloorDoesNotKeepTheHeadWalking)
{
    EXPECT_GT(DcFormation::ClearOfCrowd(kThirtyImps, 1014.0f, -881.0f, -120.0f), 1000.0f);
}

// The early stop makes a camp of its own, so it asks before it publishes one.
TEST(DcRingBesideCrowdTest, TheEarlyStopAsksTheRule)
{
    std::string const src = DcSourceScan::StripComments(DcSourceScan::ReadFile(
        DcSourceScan::ModuleSrc() / "Ai/Dungeon/DungeonClear/Action/DcPullActions.cpp"));
    std::size_t const early = src.find("DungeonClearMath::ShouldPlantEarly(");
    ASSERT_NE(early, std::string::npos);
    std::size_t const asks = src.find("RaidMayStopShort(bot, camp, safeRadius)", early);
    ASSERT_NE(asks, std::string::npos);
    EXPECT_LT(asks, src.find("PublishCamp(", early));
}

// Both places a member is sent to ask the rule: the follow ring and the camp slot.
TEST(DcRingBesideCrowdTest, TheFollowRingAndTheCampSlotAskTheRule)
{
    for (char const* file : {"Ai/Dungeon/DungeonClear/Action/DcFollowerActions.cpp",
                             "Ai/Dungeon/DungeonClear/Util/DcPullPlanner.cpp"})
    {
        std::string const src = DcSourceScan::StripComments(
            DcSourceScan::ReadFile(DcSourceScan::ModuleSrc() / file));
        EXPECT_FALSE(DcSourceScan::CallOffsets(src, "RaidRingBesideCrowd").empty());
    }
}

TEST(DcFormationTest, RaidFollowAngleSegmentsBySubgroup)
{
    constexpr float kTwoPi = 2.0f * 3.14159265f;
    for (uint8 sg = 0; sg < 8; ++sg)
    {
        float const a = DcFormation::RaidFollowAngle(sg, 42);
        EXPECT_GE(a, 0.0f);
        EXPECT_LT(a, kTwoPi);
    }
    // Distinct subgroups with the same seed land in distinct segments.
    EXPECT_NE(DcFormation::RaidFollowAngle(0, 7),
              DcFormation::RaidFollowAngle(4, 7));
}
