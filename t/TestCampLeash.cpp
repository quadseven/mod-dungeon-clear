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
#include "Ai/Dungeon/DungeonClear/Util/DcRestFloorDecision.h"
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
        uint64 id = 0;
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
        bool  arrives = true;  // false: the tank goes to an enemy that will not come
        float anchor = 0.0f;   // what the leash holds to
        bool  healerDead = false;
        uint32 now = 1000;
        float tank = 0.0f;
        float farthest = 0.0f;
        bool  recall = false;
        bool  keepsTarget = true;  // stock combat stays on the enemy it was given
        uint64 atHome = 0;
        float strikes = 0.0f;      // blows the tank has landed
        DcCampLeash::State leash;

        void Arrive()
        {
            for (std::size_t i = 0; i < enemies.size(); ++i)
                enemies[i].id = i + 1;
            if (leashed)
                leash = DcCampLeash::Arm(now, arrives);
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
            in.tankToCamp = std::fabs(tank - anchor);
            in.alone = healerDead;
            for (Enemy const& e : enemies)
            {
                if (e.asleep)
                    continue;
                float const d = std::fabs(e.at - anchor);
                in.foes.push_back({e.id, std::max(e.hp, 0.0f), d, e.alive()});
                if (!e.alive())
                    continue;
                if (e.onFollower && DcCampLeash::BeatsOutOfReach(d, 2.0f, LEASH))
                    in.followerBeaten = true;
            }
            bool const hold =
                DcCampLeash::Step(leash, in, LEASH) == DcCampLeash::Verdict::Hold;
            if (!hold)
                recall = false;
            else if (!recall && in.tankToCamp > LEASH)
                recall = DcCampLeash::MayRecall(leash);
            else if (recall && in.tankToCamp <= HOME)
            {
                recall = false;
                atHome = keepsTarget ? DcCampLeash::FoeAtHome(in, LEASH) : 0;
            }

            if (recall)
                tank += (tank > anchor ? -1.0f : 1.0f) * RUN;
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
                if (e.fights() && e.id == atHome)
                    target = &e;
            for (Enemy& e : enemies)
                if (!atHome && e.fights() && (!target || e.at > target->at))
                    target = &e;
            if (!target)
                atHome = 0;
            if (!target)
                return;
            float const gap = target->at - tank;
            if (std::fabs(gap) > MELEE)
                tank += (gap > 0 ? 1.0f : -1.0f) * RUN;
            else
            {
                target->hp -= 5.0f;
                strikes += 1.0f;
            }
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
        h.enemies = {{0, 4.0f}, {0, 5.0f}, {0, 45.0f, 0.43f}};
        Enemy sleeper;
        sleeper.asleep = true;
        sleeper.at = 38.0f;
        for (int i = 0; i < 4; ++i, sleeper.at += 2.0f)
            h.enemies.push_back(sleeper);
        return h;
    }

    DcCampLeash::Inputs Fight(uint32 now, float hp, float at = 4.0f)
    {
        DcCampLeash::Inputs in;
        in.nowMs = now;
        in.foes = {{1, hp, at, true}};
        return in;
    }

    DcCampLeash::Verdict Step(DcCampLeash::State& s, DcCampLeash::Inputs const& in)
    {
        return DcCampLeash::Step(s, in, LEASH);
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
    h.enemies = {{0, 4.0f}, {0, 35.0f, 1.0f, true}};
    h.Arrive();
    h.Run(40);
    EXPECT_FALSE(h.enemies[1].alive());
}

TEST(DcCampLeash, FallsForTheRestOfTheFightWhenNoHealthIsLost)
{
    DcCampLeash::State s = DcCampLeash::Arm(1000, true);
    EXPECT_EQ(Step(s, Fight(2000, 200.0f)), DcCampLeash::Verdict::Hold);
    EXPECT_EQ(Step(s, Fight(3000, 190.0f)), DcCampLeash::Verdict::Hold);
    uint32 t = 3000;
    for (; t + 1000 <= 3000 + DcCampLeash::STALL_MS; )
        EXPECT_EQ(Step(s, Fight(t += 1000, 190.0f)),
                  DcCampLeash::Verdict::Hold);
    EXPECT_EQ(Step(s, Fight(t += 1000, 190.0f)),
              DcCampLeash::Verdict::FellStalled);
    // Blows fall again: the leash stays down.
    EXPECT_EQ(Step(s, Fight(t += 1000, 100.0f)), DcCampLeash::Verdict::Off);
}

// An enemy that joins raises the sum. That is not a blow.
TEST(DcCampLeash, AJoinerIsNotProgress)
{
    DcCampLeash::State s = DcCampLeash::Arm(0, true);
    DcCampLeash::Verdict v = DcCampLeash::Verdict::Hold;
    for (uint32 t = 1000; t <= DcCampLeash::STALL_MS + 1000; t += 1000)
    {
        DcCampLeash::Inputs in;
        in.nowMs = t;
        for (uint32 i = 0; i < t / 1000; ++i)
            in.foes.push_back({i + 1, 100.0f, 4.0f, true});
        v = Step(s, in);
    }
    EXPECT_EQ(v, DcCampLeash::Verdict::FellStalled);
}

// A follower dies, and what beat it is on nobody for a moment. No blow was struck.
TEST(DcCampLeash, AnAttackerOffTheListForAMomentIsNotProgress)
{
    DcCampLeash::State s = DcCampLeash::Arm(0, true);
    DcCampLeash::Verdict v = DcCampLeash::Verdict::Hold;
    for (uint32 t = 1000; t <= DcCampLeash::STALL_MS + 1000; t += 1000)
    {
        DcCampLeash::Inputs in;
        in.nowMs = t;
        in.foes = {{1, 100.0f, 4.0f, true}, {2, 100.0f, 25.0f, t != 5000}};
        if (t == 6000)
            in.foes.pop_back();  // not even to be found
        v = Step(s, in);
    }
    EXPECT_EQ(v, DcCampLeash::Verdict::FellStalled);
}

TEST(DcCampLeash, AnEnemyThatDiesIsProgress)
{
    DcCampLeash::State s = DcCampLeash::Arm(0, true);
    DcCampLeash::Inputs in;
    in.foes = {{1, 100.0f, 4.0f, true}, {2, 1.0f, 4.0f, true}};
    in.nowMs = 1000;
    EXPECT_EQ(Step(s, in), DcCampLeash::Verdict::Hold);
    in.foes[1] = {2, 0.0f, 4.0f, false};
    in.nowMs = 5000;
    EXPECT_EQ(Step(s, in), DcCampLeash::Verdict::Hold);
    in.foes.pop_back();
    in.nowMs = 9000;
    EXPECT_EQ(Step(s, in), DcCampLeash::Verdict::Hold);
    in.nowMs = 13001;
    EXPECT_EQ(Step(s, in), DcCampLeash::Verdict::FellStalled);
}

// A caster stands nearer than the slow one that walks up behind it, a quarter of a yard
// at a time. The slow one is still coming.
TEST(DcCampLeash, AnEnemyStillWalkingUpIsProgressThoughANearerOneStands)
{
    DcCampLeash::State s = DcCampLeash::Arm(0, true);
    float at = 60.0f;
    for (uint32 t = 100; t <= 15000; t += 100, at -= 0.25f)
    {
        DcCampLeash::Inputs in;
        in.nowMs = t;
        in.foes = {{1, 100.0f, 20.0f, true}, {2, 100.0f, at, true}};
        ASSERT_EQ(Step(s, in), DcCampLeash::Verdict::Hold);
    }
}

// One that walks about inside the tank's reach is not coming, it is here.
TEST(DcCampLeash, AStepInsideTheReachIsNotProgress)
{
    DcCampLeash::State s = DcCampLeash::Arm(0, true);
    DcCampLeash::Verdict v = DcCampLeash::Verdict::Hold;
    float at = 18.0f;
    for (uint32 t = 1000; t <= DcCampLeash::STALL_MS + 1000; t += 1000, at -= 1.5f)
        v = Step(s, Fight(t, 100.0f, at));
    EXPECT_EQ(v, DcCampLeash::Verdict::FellStalled);
}

TEST(DcCampLeash, FallsWhenTheTankIsCalledHomeTooOften)
{
    DcCampLeash::State s = DcCampLeash::Arm(0, true);
    for (uint32 i = 0; i < DcCampLeash::MAX_RECALLS; ++i)
        EXPECT_TRUE(DcCampLeash::MayRecall(s));
    EXPECT_FALSE(DcCampLeash::MayRecall(s));
    EXPECT_FALSE(s.armed);
}

TEST(DcCampLeash, HomeAgainTheTankTurnsToTheNearestThatIsThere)
{
    DcCampLeash::Inputs in;
    in.foes = {{1, 100.0f, 25.0f, true},
               {2, 0.0f, 1.0f, false},
               {3, 50.0f, 2.0f, false},
               {4, 100.0f, 9.0f, true},
               {5, 100.0f, 5.0f, true}};
    EXPECT_EQ(DcCampLeash::FoeAtHome(in, LEASH), 5u);
    in.foes.resize(3);
    EXPECT_EQ(DcCampLeash::FoeAtHome(in, LEASH), 0u);
}

// A caster stands off while tough ones are fought at the camp. The tank must fight,
// not walk: with a target at home it strays once, and when stock combat will not keep
// that target, the leash falls within seconds.
TEST(DcCampLeashHall, ATankCalledHomeFightsThere)
{
    Hall h;
    h.enemies = {{0, 25.0f, 1.0f, true}, {0, 4.0f, 1.0f, false, 2000.0f}};
    h.Arrive();
    h.Run(30);
    EXPECT_LE(h.leash.recalls, 1u);
    EXPECT_TRUE(h.leash.armed);
    EXPECT_GT(h.strikes, 80.0f);
}

TEST(DcCampLeashHall, ATankThatWillNotStayIsLetGoWithinSeconds)
{
    Hall h;
    h.enemies = {{0, 25.0f, 1.0f, true}, {0, 4.0f, 1.0f, false, 2000.0f}};
    h.keepsTarget = false;
    h.Arrive();
    h.Run(20);
    EXPECT_FALSE(h.leash.armed);
}

// The healer beaten out there: the tank goes at once, and is held again afterwards.
TEST(DcCampLeash, AFollowerBeatenOutOfReachLetsTheTankGo)
{
    DcCampLeash::State s = DcCampLeash::Arm(0, true);
    uint32 t = 0;
    float hp = 1000.0f;
    auto step = [&](bool beaten)
    {
        DcCampLeash::Inputs in = Fight(t += 500, hp -= 1.0f);
        in.followerBeaten = beaten;
        return Step(s, in);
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
    Enemy beater{0, 30.0f};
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
    DcCampLeash::State s = DcCampLeash::Arm(0, true);
    float hp = 100000.0f;
    uint32 t = 1000;
    for (; t <= DcCampLeash::MAX_MS; t += 1000)
        ASSERT_EQ(Step(s, Fight(t, hp -= 1.0f)), DcCampLeash::Verdict::Hold);
    EXPECT_EQ(Step(s, Fight(t, hp - 1.0f)), DcCampLeash::Verdict::FellTime);
}

// The phase can outlive the fight. A tank that has walked on is not hauled back.
TEST(DcCampLeash, ALaterFightIsNotHeldByAnEarlierCamp)
{
    DcCampLeash::State s = DcCampLeash::Arm(0, true);
    EXPECT_EQ(Step(s, Fight(1000, 90.0f)), DcCampLeash::Verdict::Hold);
    EXPECT_EQ(Step(s, Fight(1000 + DcCampLeash::GAP_MS + 1, 80.0f)),
              DcCampLeash::Verdict::FellGap);
}

TEST(DcCampLeash, NobodyFightingHoldsNobody)
{
    DcCampLeash::State s = DcCampLeash::Arm(0, true);
    DcCampLeash::Inputs in;
    in.nowMs = 500;
    EXPECT_EQ(Step(s, in), DcCampLeash::Verdict::Yield);
}

TEST(DcCampLeash, SurvivesTheClockGoingRound)
{
    uint32 const start = std::numeric_limits<uint32>::max() - 500;
    DcCampLeash::State s = DcCampLeash::Arm(start, true);
    EXPECT_EQ(Step(s, Fight(start + 1000, 90.0f)),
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
        pull.campLeash = DcCampLeash::Arm(1000, true);
        pull.Transition(p, 2000);
        EXPECT_FALSE(pull.campLeash.armed) << static_cast<int>(p);
    }
}

TEST(DcCampLeashContext, HoldsNoFollower)
{
    DcPullContext pull;
    pull.phase = DcPullPhase::Engage;
    pull.campLeash = DcCampLeash::Arm(1000, true);
    EXPECT_FALSE(pull.AnchoredCampFight());
}

// The enemy will not be dragged, so the tank goes to it, and its comrade that runs
// behind it casts from deeper in the hall, beside the next pack.
namespace
{
    Hall PlantedCasterWithACasterBehind()
    {
        Hall h;
        h.anchor = 25.0f;
        h.arrives = false;
        h.enemies = {{0, 25.0f, 1.0f, true, 400.0f}, {0, 48.0f, 1.0f, true}};
        Enemy sleeper;
        sleeper.asleep = true;
        sleeper.at = 56.0f;
        for (int i = 0; i < 4; ++i, sleeper.at += 2.0f)
            h.enemies.push_back(sleeper);
        return h;
    }
}

TEST(DcCampLeashHall, WithoutTheLeashAPlantedEnemyLeadsIntoTheNextPack)
{
    Hall h = PlantedCasterWithACasterBehind();
    h.leashed = false;
    h.Arrive();
    h.Run(10);
    EXPECT_LT(h.Sleeping(), 4);
}

TEST(DcCampLeashHall, APlantedEnemyIsReachedAndTheTankStaysWithIt)
{
    Hall h = PlantedCasterWithACasterBehind();
    h.Arrive();
    h.Run(10);
    EXPECT_GT(h.tank, h.anchor - LEASH);
    EXPECT_LE(h.farthest, h.anchor + LEASH + 2 * RUN);
    EXPECT_GT(h.strikes, 10.0f);
    EXPECT_EQ(h.Sleeping(), 4);
}

// On the way to it nothing calls the tank anywhere.
TEST(DcCampLeash, DoesNotBindBeforeTheTankIsThere)
{
    DcCampLeash::State s = DcCampLeash::Arm(0, false);
    DcCampLeash::Inputs in = Fight(500, 100.0f);
    in.tankToCamp = LEASH + 8.0f;
    EXPECT_EQ(Step(s, in), DcCampLeash::Verdict::Yield);
    in = Fight(1000, 99.0f);
    in.tankToCamp = LEASH - 1.0f;
    EXPECT_EQ(Step(s, in), DcCampLeash::Verdict::Hold);
    in = Fight(1500, 98.0f);
    in.tankToCamp = LEASH + 8.0f;
    EXPECT_EQ(Step(s, in), DcCampLeash::Verdict::Hold);
}

TEST(DcCampLeash, FallsWhenNoHealerOrNoPartyIsLeft)
{
    for (bool arrived : {true, false})
    {
        DcCampLeash::State s = DcCampLeash::Arm(0, arrived);
        DcCampLeash::Inputs in = Fight(500, 100.0f);
        in.alone = true;
        EXPECT_EQ(Step(s, in), DcCampLeash::Verdict::FellAlone);
        EXPECT_EQ(Step(s, Fight(1000, 90.0f)), DcCampLeash::Verdict::Off);
    }
}

TEST(DcCampLeashContext, ArmingStartsAFreshWalkHomeAndLeavesThePartysCampAlone)
{
    DcPullContext pull;
    pull.camp = Position(1.0f, 2.0f, 3.0f);
    pull.scriptedRecall = true;
    pull.scriptedRecallBest = 20.0f;
    pull.ArmCampLeash(Position(30.0f, 2.0f, 3.0f), false, 1000);
    EXPECT_TRUE(pull.campLeash.armed);
    EXPECT_FALSE(pull.campLeash.arrived);
    EXPECT_FLOAT_EQ(pull.campLeashAt.GetPositionX(), 30.0f);
    EXPECT_FLOAT_EQ(pull.camp.GetPositionX(), 1.0f);
    EXPECT_FALSE(pull.scriptedRecall);
    EXPECT_FLOAT_EQ(pull.scriptedRecallBest, 0.0f);
}

// The wiring, which no unit test can run: a pull hands its fight to stock combat at two
// places, at the camp and at an enemy that will not be dragged. Each arms the leash,
// after the phase change that would drop it, and the combat trigger lets an armed one in.
TEST(DcCampLeashWiring, ArmedWhereAPullHandsOverAndReadByTheTrigger)
{
    auto const root = DcSourceScan::ModuleSrc() / "Ai/Dungeon/DungeonClear";
    std::string const act =
        DcSourceScan::StripComments(DcSourceScan::ReadFile(root / "Action/DcPullActions.cpp"));
    std::vector<std::string> armed;
    for (std::size_t at = act.find("pull.ArmCampLeash("); at != std::string::npos;
         at = act.find("pull.ArmCampLeash(", at + 1))
    {
        armed.push_back(act.substr(at, act.find(';', at) - at));
        std::size_t const engage =
            act.rfind("DcSetPullPhase(context, DcPullPhase::Engage);", at);
        ASSERT_NE(engage, std::string::npos);
        EXPECT_LT(at - engage, 200u);
        EXPECT_NE(act.substr(engage, at - engage).find("DcCampLeashApplies("),
                  std::string::npos);
    }
    ASSERT_EQ(armed.size(), 2u);
    EXPECT_NE(armed[0].find("(camp,"), std::string::npos);
    EXPECT_NE(armed[1].find("pulled->GetPosition()"), std::string::npos);
    EXPECT_NE(act.find("DcCampLeash::Step("), std::string::npos);
    // An enemy that stands off is in nobody's getAttackers().
    std::size_t const read = act.find("DcCampLeash::Inputs DcReadCampFight(");
    ASSERT_NE(read, std::string::npos);
    std::size_t const collect = act.find("CollectCombatHolders(", read);
    ASSERT_NE(collect, std::string::npos);
    EXPECT_LT(collect, act.find("return in;", read));

    std::string const trig = DcSourceScan::StripComments(
        DcSourceScan::ReadFile(root / "Trigger/DungeonClearTriggers.cpp"));
    EXPECT_NE(trig.find("campLeash.armed"), std::string::npos);
}

// A raid beside a crowd that nobody pulled. The leash is the same, but it holds the whole
// raid, and a beaten member does not let the tank go: a raid has other tanks for that.
TEST(DcCampLeashRaid, HoldsOnlyWhereACrowdStandsAround)
{
    unsigned const bound = DcRestFloorDecision::kRaidPackThirds;
    EXPECT_TRUE(DcCampLeash::Applies(/*raid*/ true, /*sweepMap*/ false, bound + 1));
    EXPECT_FALSE(DcCampLeash::Applies(true, false, bound));
    EXPECT_FALSE(DcCampLeash::Applies(true, true, 0));
}

TEST(DcCampLeashRaid, APartyIsAskedAboutItsMapAlone)
{
    EXPECT_TRUE(DcCampLeash::Applies(false, true, 0));
    EXPECT_FALSE(DcCampLeash::Applies(false, false, 1000));
}

TEST(DcCampLeashRaid, ABeatenMemberDoesNotLetTheTankGo)
{
    for (bool raid : {true, false})
    {
        DcCampLeash::State s = DcCampLeash::Arm(0, true, raid);
        DcCampLeash::Inputs in = Fight(500, 90.0f);
        in.followerBeaten = true;
        EXPECT_EQ(Step(s, in),
                  raid ? DcCampLeash::Verdict::Hold : DcCampLeash::Verdict::Yield);
    }
}

// Forty fight in a world whose steps can take seconds, and their fights are long.
TEST(DcCampLeashRaid, ASlowWorldAndALongFightDoNotLetARaidGo)
{
    for (bool raid : {true, false})
    {
        DcCampLeash::State s = DcCampLeash::Arm(0, true, raid);
        EXPECT_EQ(Step(s, Fight(7000, 90.0f)),
                  raid ? DcCampLeash::Verdict::Hold : DcCampLeash::Verdict::FellGap);

        s = DcCampLeash::Arm(0, true, raid);
        DcCampLeash::Verdict v = DcCampLeash::Verdict::Hold;
        float hp = 100.0f;
        uint32 now = 0;
        while (v == DcCampLeash::Verdict::Hold && now < 400000)
            v = Step(s, Fight(now += 1000, hp -= 0.1f));
        EXPECT_EQ(v, DcCampLeash::Verdict::FellTime);
        EXPECT_EQ(now, raid ? 301000u : 121000u);
    }
}

// Over five minutes a tank is thrown off its camp more often than in a party's two.
TEST(DcCampLeashRaid, IsCalledHomeMoreOftenBeforeItFalls)
{
    for (bool raid : {true, false})
    {
        DcCampLeash::State s = DcCampLeash::Arm(0, true, raid);
        int calls = 0;
        while (calls < 100 && DcCampLeash::MayRecall(s))
            ++calls;
        EXPECT_EQ(calls, raid ? 20 : 8);
        EXPECT_FALSE(s.armed);
    }
}

// But a fight after a pause is another fight, in a raid too.
TEST(DcCampLeashRaid, FallsAfterALongPause)
{
    DcCampLeash::State s = DcCampLeash::Arm(0, true, true);
    EXPECT_EQ(Step(s, Fight(16000, 90.0f)), DcCampLeash::Verdict::FellGap);
}

TEST(DcCampLeashRaid, TheWholeRaidIsHeldAsLongAsTheTank)
{
    DcPullContext pull;
    pull.Transition(DcPullPhase::Engage, 1000);
    pull.ArmCampLeash(Position(1.0f, 2.0f, 3.0f), true, 1000, /*raid*/ true);
    EXPECT_TRUE(pull.HoldsRaidAtCamp());
    EXPECT_FALSE(pull.AnchoredCampFight());
    // The enemies lose no health for too long: tank and members are free together.
    EXPECT_EQ(Step(pull.campLeash, Fight(2000, 90.0f)), DcCampLeash::Verdict::Hold);
    EXPECT_TRUE(pull.HoldsRaidAtCamp());
    DcCampLeash::Verdict v = DcCampLeash::Verdict::Hold;
    for (uint32 now = 3000; now <= 2000 + DcCampLeash::STALL_MS + 2000 &&
                            v == DcCampLeash::Verdict::Hold; now += 1000)
        v = Step(pull.campLeash, Fight(now, 90.0f));
    EXPECT_EQ(v, DcCampLeash::Verdict::FellStalled);
    EXPECT_FALSE(pull.HoldsRaidAtCamp());
}

TEST(DcCampLeashRaid, NoOtherFightHoldsTheMembers)
{
    DcPullContext pull;
    EXPECT_FALSE(pull.HoldsRaidAtCamp());
    pull.Transition(DcPullPhase::Engage, 1000);
    pull.ArmCampLeash(Position(1.0f, 2.0f, 3.0f), true, 1000);  // a party's
    EXPECT_FALSE(pull.HoldsRaidAtCamp());
    pull.ArmCampLeash(Position(1.0f, 2.0f, 3.0f), true, 1000, true);
    pull.Transition(DcPullPhase::Idle, 2000);
    EXPECT_FALSE(pull.HoldsRaidAtCamp());
}

TEST(DcCampLeashWiring, TheMembersHoldReadsTheRaidsLeash)
{
    std::string const sig = DcSourceScan::StripComments(DcSourceScan::ReadFile(
        DcSourceScan::ModuleSrc() / "Ai/Dungeon/DungeonClear/Util/DcLeaderSignal.cpp"));
    std::size_t const at = sig.find("LeaderScriptedPull(Player* bot)");
    ASSERT_NE(at, std::string::npos);
    EXPECT_LT(sig.find("HoldsRaidAtCamp()", at), sig.find("return &pull;", at));
}
