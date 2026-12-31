/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "gtest/gtest.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <vector>

#include "Ai/Dungeon/DungeonClear/Data/ScriptedPullRegistry.h"
#include "Ai/Dungeon/DungeonClear/DcPullContext.h"
#include "Ai/Dungeon/DungeonClear/Util/DcCampLeashDecision.h"
#include "DcSourceScan.h"

// The tank's camp leash in an ordinary camp fight (DcCampLeashDecision.h).
//
// The hall below is a line: the camp stands at 0, the pack comes from the right and
// the packs nobody has pulled stand beyond it. Every tick of 250 ms the tank either
// chases its target, as stock combat does, or walks home, as the maneuver does. Whom
// stock combat picks is its own business; here it is the worst case, the one farthest
// out. The party stands at the camp and shoots whoever is nearest to it.

namespace
{
    float constexpr LEASH = DC_SCRIPTED_PULL_LEASH;
    float constexpr HOME = DC_SCRIPTED_PULL_RECALL_HOME;
    uint32 constexpr TICK = 250;
    float constexpr RUN = 7.0f * TICK / 1000.0f;
    float constexpr MELEE = 5.0f;

    struct Enemy
    {
        float at = 0.0f;
        float speed = 1.0f;       // of a normal run
        bool  keepsAway = false;  // casts from where it stands
        float hp = 100.0f;
        bool  asleep = false;     // a pack nobody has pulled: wakes to a tank in reach
        bool  onFollower = false; // beats a follower who stands beside it
        bool  alive() const { return hp > 0.0f; }
        bool  fights() const { return alive() && !asleep; }
    };

    struct Hall
    {
        std::vector<Enemy> enemies;
        bool  leashed = true;
        uint32 now = 1000;
        float tank = 0.0f;
        float farthest = 0.0f;
        bool  recall = false;
        DcCampLeash::State leash;

        void Arrive()
        {
            if (leashed)
                leash = DcCampLeash::Arm(now);
        }

        int Sleeping() const
        {
            return static_cast<int>(std::count_if(enemies.begin(), enemies.end(),
                [](Enemy const& e) { return e.alive() && e.asleep; }));
        }

        void Tick()
        {
            now += TICK;
            DcCampLeash::Inputs in;
            in.nowMs = now;
            for (Enemy const& e : enemies)
            {
                if (!e.fights())
                    continue;
                float const d = std::fabs(e.at);
                in.nearest = in.anyEnemy ? std::min(in.nearest, d) : d;
                in.anyEnemy = true;
                in.hpSum += e.hp;
                if (e.onFollower && DcCampLeash::BeatsOutOfReach(d, 2.0f, LEASH))
                    in.followerBeaten = true;
            }
            bool const hold = DcCampLeash::Step(leash, in) == DcCampLeash::Verdict::Hold;
            if (!hold)
                recall = false;
            else if (tank > LEASH)
                recall = true;
            else if (tank <= HOME)
                recall = false;

            if (recall)
                tank -= RUN;
            else
                Chase();
            farthest = std::max(farthest, tank);
            Shoot();

            for (Enemy& e : enemies)
            {
                if (e.asleep && std::fabs(e.at - tank) < 15.0f)
                    e.asleep = false;
                if (e.fights() && !e.keepsAway && !e.onFollower &&
                    std::fabs(e.at - tank) > MELEE)
                    e.at += (tank > e.at ? 1.0f : -1.0f) * RUN * e.speed;
            }
        }

        void Chase()
        {
            Enemy* target = nullptr;
            for (Enemy& e : enemies)
                if (e.fights() && (!target || e.at > target->at))
                    target = &e;
            if (!target)
                return;
            float const gap = target->at - tank;
            if (std::fabs(gap) > MELEE)
                tank += (gap > 0 ? 1.0f : -1.0f) * RUN;
            else
                target->hp -= 5.0f;
        }

        void Shoot()
        {
            Enemy* target = nullptr;
            for (Enemy& e : enemies)
                if (e.fights() && std::fabs(e.at) <= 30.0f &&
                    (!target || std::fabs(e.at) < std::fabs(target->at)))
                    target = &e;
            if (target)
                target->hp -= 3.0f;
        }

        void Run(uint32 seconds)
        {
            for (uint32 i = 0; i < seconds * 1000 / TICK; ++i)
                Tick();
        }
    };

    // Two that arrive with the tank, one from further down at less than half speed, and a
    // pack asleep on its way.
    Hall SlowWalkerBeforeASleepingPack()
    {
        Hall h;
        h.enemies = {{4.0f}, {5.0f}, {45.0f, 0.43f}};
        Enemy sleeper;
        sleeper.asleep = true;
        sleeper.at = 38.0f;
        for (int i = 0; i < 4; ++i, sleeper.at += 2.0f)
            h.enemies.push_back(sleeper);
        return h;
    }

    DcCampLeash::Inputs Fight(uint32 now, float hp, float nearest = 4.0f)
    {
        DcCampLeash::Inputs in;
        in.nowMs = now;
        in.anyEnemy = true;
        in.hpSum = hp;
        in.nearest = nearest;
        return in;
    }
}

// The wipe this is for: without the leash the chase wakes the pack behind.
TEST(DcCampLeashHall, WithoutTheLeashTheChaseWakesTheNextPack)
{
    Hall h = SlowWalkerBeforeASleepingPack();
    h.leashed = false;
    h.Arrive();
    h.Run(20);
    EXPECT_GT(h.farthest, LEASH + 5.0f);
    EXPECT_LT(h.Sleeping(), 4);
}

TEST(DcCampLeashHall, WithTheLeashTheSlowOneIsFoughtAtCampAndThePackSleeps)
{
    Hall h = SlowWalkerBeforeASleepingPack();
    h.Arrive();
    h.Run(40);
    EXPECT_LE(h.farthest, LEASH + 2 * RUN);
    EXPECT_EQ(h.Sleeping(), 4);
    for (int i = 0; i < 3; ++i)
        EXPECT_FALSE(h.enemies[i].alive()) << i;
}

// The way out by progress: a caster that never comes must not stop the run.
TEST(DcCampLeashHall, ACasterThatKeepsAwayIsReachedInTheEnd)
{
    Hall h;
    h.enemies = {{4.0f}, {35.0f, 1.0f, true}};
    h.Arrive();
    h.Run(40);
    EXPECT_FALSE(h.enemies[1].alive());
}

TEST(DcCampLeash, FallsForTheRestOfTheFightWhenNoHealthIsLost)
{
    DcCampLeash::State s = DcCampLeash::Arm(1000);
    EXPECT_EQ(DcCampLeash::Step(s, Fight(2000, 200.0f)), DcCampLeash::Verdict::Hold);
    EXPECT_EQ(DcCampLeash::Step(s, Fight(3000, 190.0f)), DcCampLeash::Verdict::Hold);
    uint32 t = 3000;
    for (; t + 1000 <= 3000 + DcCampLeash::STALL_MS; )
        EXPECT_EQ(DcCampLeash::Step(s, Fight(t += 1000, 190.0f)),
                  DcCampLeash::Verdict::Hold);
    EXPECT_EQ(DcCampLeash::Step(s, Fight(t += 1000, 190.0f)),
              DcCampLeash::Verdict::FellStalled);
    // Blows fall again: the leash stays down.
    EXPECT_EQ(DcCampLeash::Step(s, Fight(t += 1000, 100.0f)), DcCampLeash::Verdict::Off);
}

// An enemy that joins raises the sum. That is not a blow.
TEST(DcCampLeash, AJoinerIsNotProgress)
{
    DcCampLeash::State s = DcCampLeash::Arm(0);
    DcCampLeash::Verdict v = DcCampLeash::Verdict::Hold;
    for (uint32 t = 1000; t <= DcCampLeash::STALL_MS + 1000; t += 1000)
        v = DcCampLeash::Step(s, Fight(t, 100.0f * (t / 1000)));
    EXPECT_EQ(v, DcCampLeash::Verdict::FellStalled);
}

TEST(DcCampLeash, AnEnemyStillWalkingUpIsProgress)
{
    DcCampLeash::State s = DcCampLeash::Arm(0);
    float at = 45.0f;
    for (uint32 t = 1000; t <= 13000; t += 1000, at -= 3.0f)
        EXPECT_EQ(DcCampLeash::Step(s, Fight(t, 100.0f, at)), DcCampLeash::Verdict::Hold)
            << t;
}

// The healer beaten out there: the tank goes at once, and is held again afterwards.
TEST(DcCampLeash, AFollowerBeatenOutOfReachLetsTheTankGo)
{
    DcCampLeash::State s = DcCampLeash::Arm(0);
    uint32 t = 0;
    float hp = 1000.0f;
    auto step = [&](bool beaten)
    {
        DcCampLeash::Inputs in = Fight(t += 500, hp -= 1.0f);
        in.followerBeaten = beaten;
        return DcCampLeash::Step(s, in);
    };
    for (uint32 n = 0; n < DcCampLeash::MAX_RESCUES; ++n)
    {
        EXPECT_EQ(step(false), DcCampLeash::Verdict::Hold);
        EXPECT_EQ(step(true), DcCampLeash::Verdict::Yield);
        EXPECT_EQ(step(true), DcCampLeash::Verdict::Yield);  // the same rescue
    }
    EXPECT_EQ(step(false), DcCampLeash::Verdict::Hold);
    EXPECT_EQ(step(true), DcCampLeash::Verdict::FellRescues);
    EXPECT_EQ(step(false), DcCampLeash::Verdict::Off);
}

TEST(DcCampLeashHall, TheTankReachesAFollowerBeatenDownTheHall)
{
    Hall h;
    Enemy beater{30.0f};
    beater.onFollower = true;
    h.enemies = {beater};
    h.Arrive();
    h.Run(6);
    EXPECT_GT(h.farthest, 20.0f);
}

TEST(DcCampLeash, OnlyABeatingOutOfReachCounts)
{
    EXPECT_TRUE(DcCampLeash::BeatsOutOfReach(30.0f, 2.0f, LEASH));
    // From the edge of the leash the tank hits this one.
    EXPECT_FALSE(DcCampLeash::BeatsOutOfReach(LEASH + 4.0f, 2.0f, LEASH));
    // It casts at somebody from afar; most halls hold one, and it would end every leash.
    EXPECT_FALSE(DcCampLeash::BeatsOutOfReach(30.0f, 25.0f, LEASH));
}

TEST(DcCampLeash, EndsWithItsTimeHoweverTheFightGoes)
{
    DcCampLeash::State s = DcCampLeash::Arm(0);
    float hp = 100000.0f;
    uint32 t = 1000;
    for (; t <= DcCampLeash::MAX_MS; t += 1000)
        ASSERT_EQ(DcCampLeash::Step(s, Fight(t, hp -= 1.0f)), DcCampLeash::Verdict::Hold);
    EXPECT_EQ(DcCampLeash::Step(s, Fight(t, hp - 1.0f)), DcCampLeash::Verdict::FellTime);
}

// The phase can outlive the fight. A tank that has walked on is not hauled back.
TEST(DcCampLeash, ALaterFightIsNotHeldByAnEarlierCamp)
{
    DcCampLeash::State s = DcCampLeash::Arm(0);
    EXPECT_EQ(DcCampLeash::Step(s, Fight(1000, 90.0f)), DcCampLeash::Verdict::Hold);
    EXPECT_EQ(DcCampLeash::Step(s, Fight(1000 + DcCampLeash::GAP_MS + 1, 80.0f)),
              DcCampLeash::Verdict::FellGap);
}

TEST(DcCampLeash, NobodyFightingHoldsNobody)
{
    DcCampLeash::State s = DcCampLeash::Arm(0);
    DcCampLeash::Inputs in;
    in.nowMs = 500;
    EXPECT_EQ(DcCampLeash::Step(s, in), DcCampLeash::Verdict::Yield);
}

TEST(DcCampLeash, SurvivesTheClockGoingRound)
{
    uint32 const start = std::numeric_limits<uint32>::max() - 500;
    DcCampLeash::State s = DcCampLeash::Arm(start);
    EXPECT_EQ(DcCampLeash::Step(s, Fight(start + 1000, 90.0f)),
              DcCampLeash::Verdict::Hold);
}

// Only the arrival arms it: every way into another phase, an abort into Engage
// included, leaves it down. And it holds the tank alone.
TEST(DcCampLeashContext, EveryPhaseChangeDropsIt)
{
    for (DcPullPhase p : {DcPullPhase::Idle, DcPullPhase::Forming, DcPullPhase::Advancing,
                          DcPullPhase::Returning, DcPullPhase::Engage})
    {
        DcPullContext pull;
        pull.campLeash = DcCampLeash::Arm(1000);
        pull.Transition(p, 2000);
        EXPECT_FALSE(pull.campLeash.armed) << static_cast<int>(p);
    }
}

TEST(DcCampLeashContext, HoldsNoFollower)
{
    DcPullContext pull;
    pull.phase = DcPullPhase::Engage;
    pull.campLeash = DcCampLeash::Arm(1000);
    EXPECT_FALSE(pull.AnchoredCampFight());
}

// The wiring, which no unit test can run: the arrival at camp is the one place that
// arms it, after the phase change that would drop it, and the combat trigger lets an
// armed one in.
TEST(DcCampLeashWiring, ArmedAtArrivalAndReadByTheTrigger)
{
    auto const root = DcSourceScan::ModuleSrc() / "Ai/Dungeon/DungeonClear";
    std::string const act =
        DcSourceScan::StripComments(DcSourceScan::ReadFile(root / "Action/DcPullActions.cpp"));
    std::size_t const arm = act.find("DcCampLeash::Arm(");
    ASSERT_NE(arm, std::string::npos);
    EXPECT_EQ(act.find("DcCampLeash::Arm(", arm + 1), std::string::npos);
    std::size_t const engage = act.rfind("DcSetPullPhase(context, DcPullPhase::Engage);", arm);
    ASSERT_NE(engage, std::string::npos);
    EXPECT_LT(arm - engage, 200u);
    EXPECT_NE(act.find("DcCampLeash::Step("), std::string::npos);

    std::string const trig = DcSourceScan::StripComments(
        DcSourceScan::ReadFile(root / "Trigger/DungeonClearTriggers.cpp"));
    EXPECT_NE(trig.find("campLeash.armed"), std::string::npos);
}
