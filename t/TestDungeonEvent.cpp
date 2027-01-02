/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "gtest/gtest.h"

#include <algorithm>
#include <cmath>
#include <string>

#include "Ai/Dungeon/DungeonClear/Data/DungeonEventRegistry.h"
#include "Ai/Dungeon/DungeonClear/Data/Events/DungeonEventTables.h"
#include "Ai/Dungeon/DungeonClear/Data/Events/DcScriptedTarget.h"
#include "Ai/Dungeon/DungeonClear/Overrides/BossRosterRegistry.h"
#include "Ai/Dungeon/DungeonClear/Overrides/ObjectiveHookRegistry.h"
#include "Ai/Dungeon/DungeonClear/Util/DcDefiasGunpowder.h"
#include "Ai/Dungeon/DungeonClear/Util/DungeonEventExecutor.h"
#include "Ai/Dungeon/DungeonClear/Util/DcLyceumCloseUpDecision.h"
#include "Ai/Dungeon/DungeonClear/Util/DcPackLeashDecision.h"
#include "Ai/Dungeon/DungeonClear/Util/DcPanelEventDecision.h"
#include "Ai/Dungeon/DungeonClear/Util/DcSfkSorcererGateDecision.h"
#include "Ai/Dungeon/DungeonClear/Util/DcStatusPhaseDecision.h"
#include "DcSourceScan.h"

namespace
{
    DungeonEventProgress Prog(uint32 eventId, uint32 stepIndex = 0, uint32 stepStartMs = 0)
    {
        DungeonEventProgress p;
        p.eventId = eventId;
        p.stepIndex = stepIndex;
        p.stepStartMs = stepStartMs;
        // Drive stamps progressMs on activation and on every high-water step
        // advance; baseline it to the step start so the forward-progress watchdog
        // isn't spuriously charged for time before the scenario under test began.
        p.maxStepIndex = stepIndex;
        p.progressMs = stepStartMs;
        return p;
    }
}

// --- EventBuilder ---------------------------------------------------------

TEST(EventBuilderTest, BuildsTypedStepsInOrder)
{
    DungeonEvent e = EventBuilder(5, 9, "x")
                         .Anchored(7)
                         .MoveTo(1.0f, 2.0f, 3.0f, 7.0f)
                         .UseGO(100, 12.0f)
                         .WaitForGOState(100, 1, 8000)
                         .Build();

    ASSERT_EQ(e.steps.size(), 3u);
    EXPECT_EQ(e.mapId, 5u);
    EXPECT_EQ(e.id, 9u);
    EXPECT_EQ(e.orderIndex, 7u);
    EXPECT_TRUE(e.required);
    EXPECT_EQ(e.activation, EventActivation::Anchored);

    EXPECT_EQ(e.steps[0].kind, EventStepKind::MoveTo);
    EXPECT_FLOAT_EQ(e.steps[0].radius, 7.0f);
    EXPECT_FLOAT_EQ(e.steps[0].x, 1.0f);

    EXPECT_EQ(e.steps[1].kind, EventStepKind::UseGameObject);
    EXPECT_EQ(e.steps[1].goEntry, 100u);
    EXPECT_FLOAT_EQ(e.steps[1].radius, 12.0f);

    EXPECT_EQ(e.steps[2].kind, EventStepKind::WaitForGameObjectState);
    EXPECT_EQ(e.steps[2].wantState, 1u);
    EXPECT_EQ(e.steps[2].timeoutMs, 8000u);
}

TEST(EventBuilderTest, ReportUseIsOptInAndTagsOnlyTheStepItFollows)
{
    // GameObject::Use() and the report-use opcode are not interchangeable: Use()
    // hands the script GossipHello(player, FALSE), and a GameObjectAI that keys
    // its work off that flag does nothing (BWL's Chromaggus lever does worse —
    // it marks itself spent without opening the cage). So the executor has to be
    // told which delivery a step wants, and the default must stay Use().
    DungeonEvent e = EventBuilder(469, 99, "two levers")
                         .Anchored(1)
                         .UseGO(179148, 80.0f)
                         .ReportUse()
                         .UseGO(100, 10.0f)
                         .Build();

    ASSERT_EQ(e.steps.size(), 2u);
    EXPECT_TRUE(e.steps[0].reportUse);
    EXPECT_FALSE(e.steps[1].reportUse)
        << "the modifier tags the LAST step at the time it is chained, not the event";
}

TEST(EventBuilderTest, JumpStepCarriesLandingAndRadius)
{
    // A drop-down event: walk onto the lip, then jump the off-mesh gap onto the
    // landing shelf (Wailing Caverns → Lord Serpentis).
    DungeonEvent e = EventBuilder(43, 1, "Drop to Lord Serpentis")
                         .Anchored(3)
                         .MoveTo(-100.0f, 10.0f, -20.0f, 3.0f)
                         .Jump(-120.0f, -24.0f, -28.0f, 5.0f)
                         .Build();

    ASSERT_EQ(e.steps.size(), 2u);
    EXPECT_EQ(e.steps[0].kind, EventStepKind::MoveTo);

    EventStep const& j = e.steps[1];
    EXPECT_EQ(j.kind, EventStepKind::Jump);
    EXPECT_FLOAT_EQ(j.x, -120.0f);
    EXPECT_FLOAT_EQ(j.y, -24.0f);
    EXPECT_FLOAT_EQ(j.z, -28.0f);
    EXPECT_FLOAT_EQ(j.radius, 5.0f);
}

TEST(EventBuilderTest, JumpStepDefaultRadius)
{
    DungeonEvent e = EventBuilder(43, 2, "j").Jump(1.0f, 2.0f, 3.0f).Build();
    ASSERT_EQ(e.steps.size(), 1u);
    EXPECT_EQ(e.steps[0].kind, EventStepKind::Jump);
    EXPECT_FLOAT_EQ(e.steps[0].radius, 4.0f);
}

TEST(EventBuilderTest, OptionalAndConditionalFlags)
{
    DungeonEvent e = EventBuilder(1, 1, "c").Conditional([](Player*, AiObjectContext*) { return false; }).Wait(500).Optional().Build();
    EXPECT_EQ(e.activation, EventActivation::Conditional);
    EXPECT_TRUE(static_cast<bool>(e.condition));
    EXPECT_FALSE(e.required);
    ASSERT_EQ(e.steps.size(), 1u);
    EXPECT_EQ(e.steps[0].kind, EventStepKind::Wait);
    EXPECT_EQ(e.steps[0].durationMs, 500u);
}

TEST(EventBuilderTest, EscortCreatureCarriesEscorteeAndCompletionGate)
{
    DungeonEvent e = EventBuilder(43, 2, "Escort the Disciple of Naralex")
                         .EscortCreature(/*escortee*/ 3678, /*startGossipOption*/ 0,
                                         /*doneEntry*/ 3654, /*doneBit*/ 7)
                         .Build();
    ASSERT_EQ(e.steps.size(), 1u);
    EventStep const& s = e.steps[0];
    EXPECT_EQ(s.kind, EventStepKind::EscortCreature);
    EXPECT_EQ(s.creatureEntry, 3678u);   // escortee
    EXPECT_EQ(s.gossipOption, 0);        // start option
    EXPECT_EQ(s.escortDoneEntry, 3654u); // Mutanus
    EXPECT_EQ(s.escortDoneBit, 7);       // his DungeonEncounter bit
    // Defaults applied.
    EXPECT_FLOAT_EQ(s.escortStandoff, 5.0f);
    EXPECT_FLOAT_EQ(s.escortThreatRadius, 18.0f);
    EXPECT_FLOAT_EQ(s.zBand, 20.0f);
    EXPECT_FLOAT_EQ(s.radius, 80.0f);
}

// --- DungeonEventExecutor::Advance (pure) ---------------------------------

TEST(DungeonEventAdvance, EmptyEventCompletes)
{
    DungeonEvent ev = EventBuilder(0, 1, "e").Build();
    DungeonEventProgress p = Prog(1);
    EXPECT_EQ(DungeonEventExecutor::Advance(ev, p, StepResult::Running, 1000, 30000),
              EventDriveOutcome::Completed);
}

TEST(DungeonEventAdvance, DoneWalksThroughStepsThenCompletes)
{
    DungeonEvent ev = EventBuilder(0, 1, "e").Wait(1000).Wait(1000).Build();
    DungeonEventProgress p = Prog(1, 0, 0);

    // First step Done -> still running, cursor advanced and step clock re-stamped.
    EXPECT_EQ(DungeonEventExecutor::Advance(ev, p, StepResult::Done, 500, 30000),
              EventDriveOutcome::Running);
    EXPECT_EQ(p.stepIndex, 1u);
    EXPECT_EQ(p.stepStartMs, 500u);

    // Last step Done -> whole event complete.
    EXPECT_EQ(DungeonEventExecutor::Advance(ev, p, StepResult::Done, 800, 30000),
              EventDriveOutcome::Completed);
    EXPECT_EQ(p.stepIndex, 2u);
}

TEST(DungeonEventAdvance, RunningHoldsBeforeTimeout)
{
    DungeonEvent ev = EventBuilder(0, 1, "e").WaitForSpawn(5, true, 5000).Build();
    DungeonEventProgress p = Prog(1, 0, 1000);
    EXPECT_EQ(DungeonEventExecutor::Advance(ev, p, StepResult::Running, 3000, 30000),
              EventDriveOutcome::Running);  // elapsed 2000 < 5000
    EXPECT_EQ(p.stepIndex, 0u);
}

TEST(DungeonEventAdvance, RunningTimesOutRequiredStallsOptionalSkips)
{
    DungeonEvent req = EventBuilder(0, 1, "e").WaitForSpawn(5, true, 5000).Build();
    DungeonEventProgress p1 = Prog(1, 0, 1000);
    EXPECT_EQ(DungeonEventExecutor::Advance(req, p1, StepResult::Running, 7000, 30000),
              EventDriveOutcome::Stalled);  // elapsed 6000 >= 5000

    DungeonEvent opt = EventBuilder(0, 1, "e").WaitForSpawn(5, true, 5000).Optional().Build();
    DungeonEventProgress p2 = Prog(1, 0, 1000);
    EXPECT_EQ(DungeonEventExecutor::Advance(opt, p2, StepResult::Running, 7000, 30000),
              EventDriveOutcome::Skipped);
}

TEST(DungeonEventAdvance, DefaultTimeoutUsedWhenStepHasNone)
{
    DungeonEvent ev = EventBuilder(0, 1, "e").Wait(1000).Build();  // step timeoutMs 0
    DungeonEventProgress p = Prog(1, 0, 0);
    EXPECT_EQ(DungeonEventExecutor::Advance(ev, p, StepResult::Running, 2000, 3000),
              EventDriveOutcome::Running);  // 2000 < default 3000
    EXPECT_EQ(DungeonEventExecutor::Advance(ev, p, StepResult::Running, 4000, 3000),
              EventDriveOutcome::Stalled);  // 4000 >= default 3000
}

TEST(DungeonEventAdvance, EscortCreatureNeverTimesOut)
{
    // The escort's own dead-air watchdog owns liveness; Advance must NOT escalate
    // a long-Running EscortCreature step to Failed even far past any timeout (else
    // it would fire during the Disciple's 32.5s banish / the long ritual hold).
    DungeonEvent ev = EventBuilder(43, 2, "e")
                          .EscortCreature(3678, 0, 3654, 7)
                          .Build();
    DungeonEventProgress p = Prog(2, 0, 0);
    EXPECT_EQ(DungeonEventExecutor::Advance(ev, p, StepResult::Running, 10u * 60u * 1000u, 30000),
              EventDriveOutcome::Running);
    EXPECT_EQ(p.stepIndex, 0u);  // still on the escort step
}

TEST(DungeonEventAdvance, RewindLoopReDoningStepZeroIsCaughtByForwardProgress)
{
    // Regression: Steamvault's "Open the Main Chambers Door" wedged for a whole
    // run with no stall and no log. The stale-gap rewind fired every tick (the
    // tank's out-of-combat AI tick is slower than the old flat 1s threshold), so
    // each Drive re-ran the already-satisfied leading MoveTo, which reports Done
    // and re-stamps stepStartMs. The per-step timeout could therefore never
    // accumulate, the UseGO step was never reached, and the event returned Running
    // forever. The high-water step index is the clock the rewind can't forge.
    DungeonEvent ev = EventBuilder(545, 1, "Open the Main Chambers Door")
                          .MoveTo(1.0f, 2.0f, 3.0f, 6.0f)
                          .UseGO(184126, 14.0f)
                          .Wait(6000)
                          .Build();

    DungeonEventProgress p = Prog(1, 0, 0);
    uint32 now = 0;

    // Simulate the loop: rewind to step 0, MoveTo reports Done, step -> 1, repeat.
    // The first Done is genuine forward progress (0 -> 1) and stamps progressMs;
    // every later one is not.
    for (int i = 0; i < 100; ++i)
    {
        now += 2000;  // a tick slower than the old 1s gap threshold
        p.stepIndex = 0;
        p.stepStartMs = now;  // what the rewind used to do
        EventDriveOutcome const out =
            DungeonEventExecutor::Advance(ev, p, StepResult::Done, now, 30000);
        if (out == EventDriveOutcome::Stalled)
            return;  // escalated as it should
    }
    FAIL() << "rewind loop never escalated: the event would run Running forever";
}

TEST(DungeonEventAdvance, ForwardProgressWatchdogDoesNotFireWhileStepsAdvance)
{
    // The watchdog must only catch a wedge. An event whose steps keep advancing —
    // even slowly, well past a single step timeout in total — is healthy.
    DungeonEvent ev = EventBuilder(545, 2, "e")
                          .MoveTo(0.0f, 0.0f, 0.0f, 5.0f)
                          .MoveTo(1.0f, 0.0f, 0.0f, 5.0f)
                          .MoveTo(2.0f, 0.0f, 0.0f, 5.0f)
                          .Wait(1000)
                          .Build();
    DungeonEventProgress p = Prog(2, 0, 0);

    uint32 now = 0;
    for (int i = 0; i < 3; ++i)
    {
        now += 25000;  // each step takes most of, but not all of, its timeout
        EXPECT_EQ(DungeonEventExecutor::Advance(ev, p, StepResult::Done, now, 30000),
                  EventDriveOutcome::Running);
    }
    now += 25000;
    EXPECT_EQ(DungeonEventExecutor::Advance(ev, p, StepResult::Done, now, 30000),
              EventDriveOutcome::Completed);
}

TEST(DungeonEventAdvance, ForwardProgressWatchdogSpareEscortCreature)
{
    // EscortCreature owns its own liveness (see EscortCreatureNeverTimesOut); the
    // forward-progress watchdog must respect that exemption too, or a long escort
    // that legitimately sits on one step would be failed at 3x the step timeout.
    DungeonEvent ev = EventBuilder(43, 3, "e")
                          .EscortCreature(3678, 0, 3654, 7)
                          .Build();
    DungeonEventProgress p = Prog(3, 0, 0);
    EXPECT_EQ(DungeonEventExecutor::Advance(ev, p, StepResult::Running, 10u * 60u * 1000u, 30000),
              EventDriveOutcome::Running);
}

TEST(DungeonEventAdvance, BlockedAlwaysStallsEvenWhenOptional)
{
    // Blocked means "needs the human", distinct from Failed — an optional event
    // does NOT silently skip a hard block.
    DungeonEvent ev = EventBuilder(0, 1, "e").Custom(1).Optional().Build();
    DungeonEventProgress p = Prog(1);
    EXPECT_EQ(DungeonEventExecutor::Advance(ev, p, StepResult::Blocked, 0, 30000),
              EventDriveOutcome::Stalled);
}

TEST(DungeonEventAdvance, FailedRequiredStallsOptionalSkips)
{
    DungeonEvent req = EventBuilder(0, 1, "e").Wait(1).Build();
    DungeonEventProgress p1 = Prog(1);
    EXPECT_EQ(DungeonEventExecutor::Advance(req, p1, StepResult::Failed, 0, 30000),
              EventDriveOutcome::Stalled);

    DungeonEvent opt = EventBuilder(0, 1, "e").Wait(1).Optional().Build();
    DungeonEventProgress p2 = Prog(1);
    EXPECT_EQ(DungeonEventExecutor::Advance(opt, p2, StepResult::Failed, 0, 30000),
              EventDriveOutcome::Skipped);
}

// --- DungeonEventRegistry (shipped table) ---------------------------------

TEST(DungeonEventRegistryTest, FindAndHasEvents)
{
    EXPECT_NE(DungeonEventRegistry::Find(109, 1), nullptr);  // Sunken Temple forcefield
    EXPECT_NE(DungeonEventRegistry::Find(209, 1), nullptr);  // ZulFarrak summit
    EXPECT_NE(DungeonEventRegistry::Find(209, 2), nullptr);  // ZulFarrak Gahz'rilla
    EXPECT_NE(DungeonEventRegistry::Find(230, 1), nullptr);  // BRD Ring of Law
    EXPECT_NE(DungeonEventRegistry::Find(109, 11), nullptr);  // ST Atal'alarion
    EXPECT_EQ(DungeonEventRegistry::Find(109, 99), nullptr);  // no such event
    EXPECT_EQ(DungeonEventRegistry::Find(0, 1), nullptr);    // no such map
    EXPECT_EQ(DungeonEventRegistry::Find(109, 0), nullptr);  // id 0 is "none"

    EXPECT_TRUE(DungeonEventRegistry::HasEvents(109));
    EXPECT_TRUE(DungeonEventRegistry::HasEvents(209));
    EXPECT_FALSE(DungeonEventRegistry::HasEvents(34));  // Stockades — none
}

// Sunken Temple GATE 1: the forcefield is dropped via SIX Anchored ring-anchor
// events (ids 1/12/13/14/15/16), one per Atal'ai defender, each engage-killing
// exactly ONE defender. Anchored (not conditional) because each defender sits on
// its own balcony only boss-nav's LongRangePathfinder can reach — a raw MoveTo
// walks the tank to the wrong floor-level room. Pairing two per anchor skipped
// the second (far) defender, the reported bug. The kill step has a generous
// per-step timeout (mini-boss walk + fight).
TEST(DungeonEventRegistryTest, SunkenTempleForcefieldRingAnchors)
{
    struct Anchor { uint32 id; uint32 defender; };
    for (Anchor const& a : { Anchor{1, 5717},    // Mijan
                             Anchor{12, 5716},   // Zul'Lor
                             Anchor{13, 5712},   // Zolo
                             Anchor{14, 5713},   // Gasher
                             Anchor{15, 5714},   // Loro
                             Anchor{16, 5715} }) // Hukku
    {
        DungeonEvent const* e = DungeonEventRegistry::Find(109, a.id);
        ASSERT_NE(e, nullptr);
        EXPECT_EQ(e->activation, EventActivation::Anchored);
        EXPECT_TRUE(e->required);
        ASSERT_EQ(e->steps.size(), 1u);
        EXPECT_EQ(e->steps[0].kind, EventStepKind::KillCreature);
        EXPECT_TRUE(e->steps[0].engage);
        EXPECT_EQ(e->steps[0].creatureEntry, a.defender);
        EXPECT_EQ(e->steps[0].timeoutMs, 120000u);
    }
}

// Sunken Temple GATE 2: events 2-7 are the six statue clicks, one Anchored
// (Optional) UseGO each, in entry/click order 148830..148835.
TEST(DungeonEventRegistryTest, SunkenTempleStatueClicks)
{
    uint32 const statues[6] = {148830, 148831, 148832, 148833, 148834, 148835};
    for (uint32 i = 0; i < 6; ++i)
    {
        DungeonEvent const* e = DungeonEventRegistry::Find(109, 2 + i);
        ASSERT_NE(e, nullptr);
        EXPECT_EQ(e->activation, EventActivation::Anchored);
        EXPECT_FALSE(e->required);  // optional pit wing
        ASSERT_EQ(e->steps.size(), 1u);
        EXPECT_EQ(e->steps[0].kind, EventStepKind::UseGameObject);
        EXPECT_EQ(e->steps[0].goEntry, statues[i]);
    }
}

// Sunken Temple GATE 3 + reordered bosses: the summon (8), Avatar (9),
// Weaver & Dreamscythe (10), and Atal'alarion (11) events.
TEST(DungeonEventRegistryTest, SunkenTempleIdolAvatarAndReorderedBosses)
{
    // Event 8 — Awaken the Soulflayer (optional pit-wing beat 1). The encounter
    // starts only by USING the Egg of Hakkar (10465) at the Sanctum centre — the
    // idol click is a QUESTGIVER no-op and a bare spell cast is rejected. The egg
    // summon FAILS unless used from dead centre and the objective arrive radius
    // lets boss-nav park the tank short, so a tight MoveTo precedes the UseItem to
    // walk the tank precisely to centre first (egg-positioning fix 2026-06-15).
    DungeonEvent const* idol = DungeonEventRegistry::Find(109, 8);
    ASSERT_NE(idol, nullptr);
    EXPECT_EQ(idol->activation, EventActivation::Anchored);
    EXPECT_FALSE(idol->required);
    ASSERT_EQ(idol->steps.size(), 2u);
    EXPECT_EQ(idol->steps[0].kind, EventStepKind::MoveTo);
    EXPECT_EQ(idol->steps[1].kind, EventStepKind::UseItem);
    EXPECT_EQ(idol->steps[1].itemId, 10465u);

    // Event 9 — the Avatar fight: Persistent + Optional. The summon cast spawns
    // the Shade of Hakkar, which transforms into the Avatar (8443) ON ITS OWN
    // once the Nightmare Suppressors drive its counter to 25 (~79s). The bots
    // must NOT engage the suppressors (combat stops their counter tick), so the
    // event has NO channeler pre-kill steps — it only waits for the Avatar to
    // manifest, then kills it.
    DungeonEvent const* avatar = DungeonEventRegistry::Find(109, 9);
    ASSERT_NE(avatar, nullptr);
    EXPECT_EQ(avatar->activation, EventActivation::Anchored);
    EXPECT_TRUE(avatar->persistent);
    EXPECT_FALSE(avatar->required);
    ASSERT_EQ(avatar->steps.size(), 2u);
    EXPECT_EQ(avatar->steps[0].kind, EventStepKind::WaitForSpawn);
    EXPECT_EQ(avatar->steps[0].creatureEntry, 8443u);  // Avatar of Hakkar
    EXPECT_GE(avatar->steps[0].timeoutMs, 120000u);    // long enough to manifest
    EXPECT_EQ(avatar->steps[1].kind, EventStepKind::KillCreature);
    EXPECT_EQ(avatar->steps[1].creatureEntry, 8443u);  // Avatar
    EXPECT_TRUE(avatar->steps[1].engage);

    // Event 10 — Weaver & Dreamscythe (required spine, Persistent), both engaged.
    DungeonEvent const* wd = DungeonEventRegistry::Find(109, 10);
    ASSERT_NE(wd, nullptr);
    EXPECT_TRUE(wd->persistent);
    EXPECT_TRUE(wd->required);
    ASSERT_EQ(wd->steps.size(), 2u);
    EXPECT_EQ(wd->steps[0].creatureEntry, 5720u);  // Weaver
    EXPECT_TRUE(wd->steps[0].engage);
    EXPECT_EQ(wd->steps[1].creatureEntry, 5721u);  // Dreamscythe
    EXPECT_TRUE(wd->steps[1].engage);

    // Event 11 — Atal'alarion (optional pit wing, Persistent), engaged.
    DungeonEvent const* atal = DungeonEventRegistry::Find(109, 11);
    ASSERT_NE(atal, nullptr);
    EXPECT_TRUE(atal->persistent);
    EXPECT_FALSE(atal->required);
    ASSERT_EQ(atal->steps.size(), 1u);
    EXPECT_EQ(atal->steps[0].kind, EventStepKind::KillCreature);
    EXPECT_EQ(atal->steps[0].creatureEntry, 8580u);
    EXPECT_TRUE(atal->steps[0].engage);
}

// Event 17 — central-circle PRE-CLEAR (before Jammal'an): a ClearRadius step, a
// position-based area sweep, on a Persistent + Optional objective. Cleared
// before Weaver/Dreamscythe un-phase and circle the floor.
TEST(DungeonEventRegistryTest, SunkenTempleCentralCirclePreClear)
{
    DungeonEvent const* circle = DungeonEventRegistry::Find(109, 17);
    ASSERT_NE(circle, nullptr);
    EXPECT_EQ(circle->activation, EventActivation::Anchored);
    EXPECT_TRUE(circle->persistent);
    EXPECT_FALSE(circle->required);
    ASSERT_EQ(circle->steps.size(), 1u);
    EXPECT_EQ(circle->steps[0].kind, EventStepKind::ClearRadius);
    EXPECT_TRUE(circle->steps[0].engage);          // driving action seeks & fights
    EXPECT_GT(circle->steps[0].radius, 0.0f);
    EXPECT_GT(circle->steps[0].zBand, 0.0f);       // floor band set
}

// The ClearRadius builder packs the centre, radius and floor z-band, and marks
// the step engage-driven (the objective action walks the tank in to fight).
TEST(DungeonEventBuilderTest, ClearRadiusStep)
{
    DungeonEvent e = EventBuilder(1, 1, "e")
                         .ClearRadius(10.0f, 20.0f, 30.0f, 55.0f, /*zBand*/ 18.0f)
                         .Build();
    ASSERT_EQ(e.steps.size(), 1u);
    EXPECT_EQ(e.steps[0].kind, EventStepKind::ClearRadius);
    EXPECT_FLOAT_EQ(e.steps[0].x, 10.0f);
    EXPECT_FLOAT_EQ(e.steps[0].y, 20.0f);
    EXPECT_FLOAT_EQ(e.steps[0].z, 30.0f);
    EXPECT_FLOAT_EQ(e.steps[0].radius, 55.0f);
    EXPECT_FLOAT_EQ(e.steps[0].zBand, 18.0f);
    EXPECT_TRUE(e.steps[0].engage);
}

// ZulFarrak temple (Executioner / Bly's Band) event: a PERSISTENT anchored step
// list that runs the whole pyramid set-piece — kill the executioner, crack a cage
// (UseGO), survive the waves (wait for Sezz'ziz), descend to kill the temple
// bosses (engage steps), gossip Weegli (door) then Bly (fight), and kill Bly.
TEST(DungeonEventRegistryTest, ZulFarrakTempleEventShape)
{
    DungeonEvent const* e = DungeonEventRegistry::Find(209, 1);
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(e->activation, EventActivation::Anchored);
    EXPECT_TRUE(e->persistent);
    EXPECT_TRUE(e->required);

    ASSERT_EQ(e->steps.size(), 9u);

    // 1. kill the executioner (engage-driven), then crack a cage to start it.
    EXPECT_EQ(e->steps[0].kind, EventStepKind::KillCreature);
    EXPECT_EQ(e->steps[0].creatureEntry, 7274u);
    EXPECT_TRUE(e->steps[0].engage);
    EXPECT_EQ(e->steps[1].kind, EventStepKind::UseGameObject);
    EXPECT_EQ(e->steps[1].goEntry, 141073u);

    // 2. GARRISON the ramp head (MoveTo with a monotonic instance-phase gate):
    //    hold there — re-moving if combat displaced the tank — until DATA_PYRAMID
    //    (0) reaches WAVE_3 (7).
    EXPECT_EQ(e->steps[2].kind, EventStepKind::MoveTo);
    EXPECT_EQ(e->steps[2].instanceDataId, 0);   // DATA_PYRAMID
    EXPECT_EQ(e->steps[2].instanceDataMin, 7u);  // PYRAMID_WAVE_3

    // 3. descend and kill the two temple bosses (engage-driven).
    EXPECT_EQ(e->steps[3].kind, EventStepKind::KillCreature);
    EXPECT_EQ(e->steps[3].creatureEntry, 7796u);  // Nekrum
    EXPECT_TRUE(e->steps[3].engage);
    EXPECT_EQ(e->steps[4].kind, EventStepKind::KillCreature);
    EXPECT_EQ(e->steps[4].creatureEntry, 7275u);  // Sezz'ziz
    EXPECT_TRUE(e->steps[4].engage);

    // 4. goblin FIRST (opens the door), then a short dwell before provoking Bly.
    //    Both gossips skip if the NPC is dead so a lost helper can't deadlock, and
    //    wait for the crew to finish walking down before talking.
    EXPECT_EQ(e->steps[5].kind, EventStepKind::Gossip);
    EXPECT_EQ(e->steps[5].creatureEntry, 7607u);  // Weegli
    EXPECT_TRUE(e->steps[5].skipIfMissing);
    EXPECT_TRUE(e->steps[5].waitForStill);
    EXPECT_EQ(e->steps[6].kind, EventStepKind::Wait);
    EXPECT_GT(e->steps[6].durationMs, 0u);

    // 5. human starts the fight; killing Bly ends the event.
    EXPECT_EQ(e->steps[7].kind, EventStepKind::Gossip);
    EXPECT_EQ(e->steps[7].creatureEntry, 7604u);  // Bly
    EXPECT_TRUE(e->steps[7].skipIfMissing);
    EXPECT_TRUE(e->steps[7].waitForStill);
    EXPECT_EQ(e->steps[8].kind, EventStepKind::KillCreature);
    EXPECT_EQ(e->steps[8].creatureEntry, 7604u);
    EXPECT_TRUE(e->steps[8].engage);
}

// ZulFarrak Sacred Pool (Gahz'rilla) event (map 209, id 2): a PERSISTENT anchored
// step list ordered LAST (anchor at encounterIndex 8). Ring the gong (UseGO 141832)
// to summon Gahz'rilla, WAIT for it to emerge, then engage and kill it. The
// WaitForSpawn between the ring and the kill is essential — without it the kill
// step would read "no live boss" before the summon and false-complete.
TEST(DungeonEventRegistryTest, ZulFarrakGahzrillaEventShape)
{
    DungeonEvent const* e = DungeonEventRegistry::Find(209, 2);
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(e->activation, EventActivation::Anchored);
    EXPECT_TRUE(e->persistent);
    EXPECT_TRUE(e->required);

    ASSERT_EQ(e->steps.size(), 3u);

    // 1. ring the gong -> summons Gahz'rilla (go->Use cheats the lock, no mallet).
    EXPECT_EQ(e->steps[0].kind, EventStepKind::UseGameObject);
    EXPECT_EQ(e->steps[0].goEntry, 141832u);

    // 2. hold until the summoned boss has materialised.
    EXPECT_EQ(e->steps[1].kind, EventStepKind::WaitForSpawn);
    EXPECT_EQ(e->steps[1].creatureEntry, 7273u);
    EXPECT_TRUE(e->steps[1].wantAlive);

    // 3. engage and kill it (the pool boss does not auto-aggro).
    EXPECT_EQ(e->steps[2].kind, EventStepKind::KillCreature);
    EXPECT_EQ(e->steps[2].creatureEntry, 7273u);
    EXPECT_TRUE(e->steps[2].engage);
}

// Blackrock Depths Ring of Law (map 230): a PERSISTENT anchored event that walks
// the tank onto the centre trigger, ensures the encounter started (Custom
// fallback), then holds dead-centre until TYPE_RING_OF_LAW (1) reaches DONE (3)
// while the random waves + boss are fought reactively. NOT a ClearRadius/count
// gate (those would false-complete in the empty-floor windows).
TEST(DungeonEventRegistryTest, BlackrockRingOfLawEventShape)
{
    DungeonEvent const* e = DungeonEventRegistry::Find(230, 1);
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(e->activation, EventActivation::Anchored);
    EXPECT_EQ(e->orderIndex, 3u);  // between Grebmar (2) and Loregrain (4)
    EXPECT_TRUE(e->persistent);
    EXPECT_TRUE(e->required);

    ASSERT_EQ(e->steps.size(), 3u);

    // 1. settle on the arena centre (area trigger 1526 spot).
    EXPECT_EQ(e->steps[0].kind, EventStepKind::MoveTo);
    EXPECT_FLOAT_EQ(e->steps[0].x, 596.432f);
    EXPECT_EQ(e->steps[0].instanceDataId, -1);  // plain MoveTo, no gate

    // 2. ensure the encounter started (Custom -> EnsureRingStarted hook id 1).
    EXPECT_EQ(e->steps[1].kind, EventStepKind::Custom);
    EXPECT_EQ(e->steps[1].hookId, 1u);

    // 3. garrison the centre until TYPE_RING_OF_LAW (1) reaches DONE (3); long
    //    timeout for the boss fight. The garrison re-runs the SAME start hook
    //    while it holds, because the state is not monotonic (npc_grimstone's
    //    no-victim watchdog resets it to NOT_STARTED).
    EXPECT_EQ(e->steps[2].kind, EventStepKind::MoveTo);
    EXPECT_EQ(e->steps[2].instanceDataId, 1);    // TYPE_RING_OF_LAW
    EXPECT_EQ(e->steps[2].instanceDataMin, 3u);  // EncounterState::DONE
    EXPECT_EQ(e->steps[2].timeoutMs, 600000u);
    EXPECT_EQ(e->steps[2].hookId, 1u);           // .WhileHolding(EnsureRingStarted)
    EXPECT_FLOAT_EQ(e->steps[2].radius, e->steps[0].radius)
        << "walk-in and hold must agree on where the centre is";
}

// Blackrock Depths Shadowforge Lock (map 230 event 2): walk to the lever in the
// East Garrison, pull it, then confirm the Giant Doors it drives actually closed.
// ANCHORED because the lever is 113yd from — and a floor above — the doors it
// moves, so only boss-nav can deliver the tank to it.
TEST(DungeonEventRegistryTest, BlackrockShadowforgeLockEventShape)
{
    DungeonEvent const* e = DungeonEventRegistry::Find(230, 2);
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(e->activation, EventActivation::Anchored);
    EXPECT_EQ(e->orderIndex, 9u);  // between Bael'Gar (8) and Angerforge (9)
    EXPECT_TRUE(e->required);

    ASSERT_EQ(e->steps.size(), 3u);

    // 1. settle at the lever, on the garrison floor beneath it.
    EXPECT_EQ(e->steps[0].kind, EventStepKind::MoveTo);
    EXPECT_FLOAT_EQ(e->steps[0].x, 615.61f);
    EXPECT_FLOAT_EQ(e->steps[0].y, -49.78f);
    EXPECT_EQ(e->steps[0].instanceDataId, -1);  // plain MoveTo, no gate

    // 2. pull it. UseGO goes straight through GameObject::Use(), whose DOOR
    //    branch has no lock check — which is how the Shadowforge Key is bypassed.
    EXPECT_EQ(e->steps[1].kind, EventStepKind::UseGameObject);
    EXPECT_EQ(e->steps[1].goEntry, 161460u);  // The Shadowforge Lock

    // 3. gate on the DOORS, not on the lever: the lever flipping only proves the
    //    click landed, GO_STATE_READY (1) on 157923 proves its SmartAI chain ran.
    EXPECT_EQ(e->steps[2].kind, EventStepKind::WaitForGameObjectState);
    EXPECT_EQ(e->steps[2].goEntry, 157923u);  // Giant Doors
    EXPECT_EQ(e->steps[2].wantState, 1u);     // GO_STATE_READY == shut
    EXPECT_GT(e->steps[2].radius, 113.0f)
        << "the doors are 113yd from the lever — the scan must reach them";
}

// Blackrock Depths Hurley's Kegs (map 230 event 3): walk between the kegs, then
// hook 52 uses all three kegs and gates on Hurley having arrived. A WaitForSpawn would be
// the wrong gate — Hurley exists (invisible, immune) from spawn — so the hook is
// both the click and the gate.
TEST(DungeonEventRegistryTest, BlackrockHurleyKegsEventShape)
{
    namespace B = DcBlackrockDepths;
    DungeonEvent const* e = DungeonEventRegistry::Find(B::MAP_ID, B::EVENT_HURLEY_KEGS);
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(e->activation, EventActivation::Anchored);
    EXPECT_EQ(e->orderIndex, 11u);  // Hurley's own bit
    EXPECT_TRUE(e->required);

    ASSERT_EQ(e->steps.size(), 2u);
    EXPECT_EQ(e->steps[0].kind, EventStepKind::MoveTo);
    EXPECT_FLOAT_EQ(e->steps[0].x, B::KEG_X);
    EXPECT_FLOAT_EQ(e->steps[0].y, B::KEG_Y);
    EXPECT_EQ(e->steps[1].kind, EventStepKind::Custom);
    EXPECT_EQ(e->steps[1].hookId, B::HOOK_WAKE_HURLEY);
    EXPECT_GT(e->steps[1].timeoutMs, 30000u) << "covers Hurley's walk to the floor";
    for (EventStep const& st : e->steps)
        EXPECT_NE(st.kind, EventStepKind::WaitForSpawn)
            << "Hurley is alive from spawn; a spawn gate would pass before any keg is used";
}

// Blackrock Depths Ribbly's Challenge (map 230 event 4): one gossip, menu 1970
// option 0, whose SmartAI turns Ribbly and his cronies hostile on the speaker. A
// dead Ribbly completes the objective rather than stalling it.
TEST(DungeonEventRegistryTest, BlackrockRibblyChallengeEventShape)
{
    namespace B = DcBlackrockDepths;
    DungeonEvent const* e = DungeonEventRegistry::Find(B::MAP_ID, B::EVENT_RIBBLY);
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(e->activation, EventActivation::Anchored);
    EXPECT_EQ(e->orderIndex, 12u);  // Ribbly's reordered slot
    ASSERT_EQ(e->steps.size(), 1u);
    EXPECT_EQ(e->steps[0].kind, EventStepKind::Gossip);
    EXPECT_EQ(e->steps[0].creatureEntry, B::NPC_RIBBLY);
    EXPECT_EQ(e->steps[0].gossipOption, 0);
    EXPECT_TRUE(e->steps[0].skipIfMissing);
}

// Blackrock Depths Rocknot's Ale Run (map 230 event 5): buy the ale from Plugger
// (hook 54), hand it to Rocknot (hook 47), back off his walk, latch the Bar Door
// reaching state 2 and then Phalanx turning hostile at it (hook 55). NOT an
// instance-data garrison: TYPE_BAR reads SPECIAL (4) for the whole escort, which
// already satisfies a `>= DONE (3)` gate.
TEST(DungeonEventRegistryTest, BlackrockRocknotAleRunEventShape)
{
    namespace B = DcBlackrockDepths;
    DungeonEvent const* e = DungeonEventRegistry::Find(B::MAP_ID, B::EVENT_ROCKNOT);
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(e->activation, EventActivation::Anchored);
    EXPECT_EQ(e->orderIndex, 13u);  // Phalanx's reordered slot
    EXPECT_TRUE(e->persistent) << "the buy and the hand-in walk the tank off the anchor";
    EXPECT_TRUE(e->required);

    ASSERT_EQ(e->steps.size(), 7u);
    EXPECT_EQ(e->steps[0].kind, EventStepKind::MoveTo);
    EXPECT_FLOAT_EQ(e->steps[0].x, B::ROCKNOT_HOLD_X);
    EXPECT_FLOAT_EQ(e->steps[0].y, B::ROCKNOT_HOLD_Y);
    // The rest hold comes BEFORE the buy: the ale run is the point of no return
    // (the Keg Trap turns the whole bar on the party), and run 1816286 started it
    // without looking at the party. Its step timeout outlasts the smart rest
    // failsafe (180s) so the failsafe, not a stalled run, ends a stuck rest.
    EXPECT_EQ(e->steps[1].kind, EventStepKind::Custom);
    EXPECT_EQ(e->steps[1].hookId, B::HOOK_ALE_PARTY_READY);
    EXPECT_GT(e->steps[1].timeoutMs, 180000u);
    EXPECT_TRUE(ObjectiveHookRegistry::Has(B::HOOK_ALE_PARTY_READY));
    EXPECT_EQ(e->steps[2].kind, EventStepKind::Custom);
    EXPECT_EQ(e->steps[2].hookId, B::HOOK_BUY_ROCKNOT_ALE);
    EXPECT_EQ(e->steps[3].kind, EventStepKind::Custom);
    EXPECT_EQ(e->steps[3].hookId, B::HOOK_START_ROCKNOT_ALE_RUN);
    EXPECT_EQ(e->steps[4].kind, EventStepKind::MoveTo);
    EXPECT_FLOAT_EQ(e->steps[4].x, B::ROCKNOT_HOLD_X);
    EXPECT_FLOAT_EQ(e->steps[4].y, B::ROCKNOT_HOLD_Y);
    EXPECT_EQ(e->steps[5].kind, EventStepKind::WaitForGameObjectState);
    EXPECT_EQ(e->steps[5].goEntry, B::GO_BAR_DOOR);
    EXPECT_EQ(e->steps[5].wantState, 2u);  // GO_STATE_ACTIVE_ALTERNATIVE, as npc_rocknot sets it
    EXPECT_GE(e->steps[5].timeoutMs, 60000u) << "the escort alone is ~40s";
    EXPECT_EQ(e->steps[6].kind, EventStepKind::Custom);
    EXPECT_EQ(e->steps[6].hookId, B::HOOK_PHALANX_AT_DOOR)
        << "the door breaks 7s before Phalanx even starts his run to it";
    EXPECT_GE(e->steps[6].timeoutMs, 22000u) << "7s cork delay + his 15s run cap";
    for (EventStep const& st : e->steps)
        EXPECT_NE(st.instanceDataId, static_cast<int32>(B::TYPE_BAR))
            << "TYPE_BAR is SPECIAL (>= DONE) for the whole escort";
}

// Blackrock Depths Tomb of the Seven (map 230 event 6): garrison Doom'rel's tier,
// muster everyone inside (the gossip seals both doors), take his challenge, then
// hold until TYPE_TOMB_OF_SEVEN is DONE. The hold carries the reset watch, whose
// Restart rewinds the event to re-muster and re-challenge after the 15s reset.
TEST(DungeonEventRegistryTest, BlackrockTombOfSevenEventShape)
{
    namespace B = DcBlackrockDepths;
    DungeonEvent const* e = DungeonEventRegistry::Find(B::MAP_ID, B::EVENT_TOMB_OF_SEVEN);
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(e->activation, EventActivation::Anchored);
    EXPECT_EQ(e->orderIndex, 16u);  // Anger'rel's credit bit
    EXPECT_TRUE(e->persistent);
    EXPECT_TRUE(e->required);

    ASSERT_EQ(e->steps.size(), 4u);
    EXPECT_EQ(e->steps[0].kind, EventStepKind::MoveTo);
    EXPECT_FLOAT_EQ(e->steps[0].x, B::TOMB_HOLD_X);
    EXPECT_EQ(e->steps[1].kind, EventStepKind::Custom);
    EXPECT_EQ(e->steps[1].hookId, B::HOOK_TOMB_MUSTER);
    EXPECT_EQ(e->steps[2].kind, EventStepKind::Gossip);
    EXPECT_EQ(e->steps[2].creatureEntry, B::NPC_DOOMREL);
    EXPECT_EQ(e->steps[2].gossipOption, 0);
    EXPECT_EQ(e->steps[3].kind, EventStepKind::MoveTo);
    EXPECT_EQ(e->steps[3].instanceDataId, static_cast<int32>(B::TYPE_TOMB_OF_SEVEN));
    EXPECT_EQ(e->steps[3].instanceDataMin, B::STATE_DONE);
    EXPECT_EQ(e->steps[3].hookId, B::HOOK_TOMB_RESET_WATCH);
    EXPECT_FLOAT_EQ(e->steps[3].radius, e->steps[0].radius)
        << "walk-in and hold must agree on where the garrison is";
    EXPECT_GE(e->steps[3].timeoutMs, 7u * 30000u) << "seven ghosts wake 30s apart";
    EXPECT_TRUE(ObjectiveHookRegistry::Has(B::HOOK_TOMB_MUSTER));
    EXPECT_TRUE(ObjectiveHookRegistry::Has(B::HOOK_TOMB_RESET_WATCH));
}

// The garrison has to be a spot every ghost can wake onto: each one picks the
// nearest player within 130yd of its OWN spawn, and a ghost that wakes with
// nobody in range sits idle out of combat until the 15s reset. And a member
// standing inside the muster must be well inside the tomb's entrance door.
TEST(DungeonEventRegistryTest, BlackrockTombGarrisonReachesEveryGhost)
{
    namespace B = DcBlackrockDepths;
    for (B::TombGhost const& g : B::TOMB_GHOSTS)
    {
        float const d = std::hypot(g.x - B::TOMB_HOLD_X, g.y - B::TOMB_HOLD_Y);
        // The whole muster circle, not just its centre.
        EXPECT_LT(d + B::TOMB_MUSTER_RADIUS, B::TOMB_WAKE_RANGE) << "ghost " << g.entry << " at " << d << "yd";
    }
    // Entrance door 170576 at (1230.33, -205.21).
    EXPECT_GT(std::hypot(1230.33f - B::TOMB_HOLD_X, -205.21f - B::TOMB_HOLD_Y), B::TOMB_MUSTER_RADIUS + 30.0f);
}

// Blackrock Depths Lyceum (map 230 events 7/8): one event per brazier, each
// hunt -> loot -> walk -> light. The torch hook can Restart back to the hunt, so
// the hunt and the hook MUST scan with the same radius (a hook that sees a keeper
// the hunt does not would rewind forever), and every pool-1550 point must be
// inside it from both stands.
TEST(DungeonEventRegistryTest, BlackrockLyceumBrazierEventShapes)
{
    namespace B = DcBlackrockDepths;
    // ax/ay: the event's anchor (its step 0) — the door for the south event, the
    // south stand for the north one, never its own brazier. sx/sy: its brazier
    // stand (step 3).
    struct Want { uint32 eventId; uint32 lightHook; float ax, ay, sx, sy; uint32 completeGo; };
    Want const wants[] = {
        { B::EVENT_LYCEUM_SOUTH, B::HOOK_LIGHT_BRAZIER_S, B::LYCEUM_ENTRY_X, B::LYCEUM_ENTRY_Y,
          B::BRAZIER_S_X, B::BRAZIER_S_Y, B::GO_BRAZIER_S },
        { B::EVENT_LYCEUM_NORTH, B::HOOK_LIGHT_BRAZIER_N, B::BRAZIER_S_X, B::BRAZIER_S_Y,
          B::BRAZIER_N_X, B::BRAZIER_N_Y, B::GO_GOLEM_DOOR_N },
    };
    for (Want const& w : wants)
    {
        DungeonEvent const* e = DungeonEventRegistry::Find(B::MAP_ID, w.eventId);
        ASSERT_NE(e, nullptr) << w.eventId;
        EXPECT_EQ(e->activation, EventActivation::Anchored);
        EXPECT_EQ(e->orderIndex, 17u);  // Magmus's bit
        EXPECT_TRUE(e->persistent);
        EXPECT_FALSE(e->drivesInCombat) << "the in-combat rung is conditional-only";
        EXPECT_EQ(e->completeGoEntry, w.completeGo);
        EXPECT_EQ(e->completeGoState, B::GO_STATE_LIT_OR_OPEN);

        ASSERT_GE(e->steps.size(), 5u);
        // Step 0 arms the persistence sticky (a leading MoveTo is the only shape
        // IsPersistentAnchoredEventActive counts as started); led by the hunt, the
        // tank ping-ponged on the arriveRadius ring (tr-20261018-093304-1). Its
        // radius is the hunt's scan, so a Restart rewind is Done on the spot.
        EXPECT_EQ(e->steps[0].kind, EventStepKind::MoveTo);
        EXPECT_FLOAT_EQ(e->steps[0].x, w.ax);
        EXPECT_FLOAT_EQ(e->steps[0].y, w.ay);
        EXPECT_FLOAT_EQ(e->steps[0].radius, B::LYCEUM_KEEPER_SCAN);
        EXPECT_EQ(e->steps[0].hookId, 0u) << "a plain MoveTo, never a garrison";
        EXPECT_EQ(e->steps[0].creatureEntry, 0u) << "a plain MoveTo, never a garrison";
        EXPECT_EQ(e->steps[1].kind, EventStepKind::KillCreature);
        EXPECT_TRUE(e->steps[1].engage);
        EXPECT_EQ(e->steps[1].creatureEntry, B::NPC_FLAME_KEEPER);
        EXPECT_FLOAT_EQ(e->steps[1].radius, B::LYCEUM_KEEPER_SCAN);
        EXPECT_EQ(e->steps[2].kind, EventStepKind::Custom);
        EXPECT_EQ(e->steps[2].hookId, B::HOOK_GATHER_TORCH);
        EXPECT_EQ(e->steps[2].timeoutMs, B::TORCH_WAIT_MS);
        EXPECT_GT(B::TORCH_WAIT_MS, 300000u) << "one pool respawn plus slack";
        EXPECT_EQ(e->steps[3].kind, EventStepKind::MoveTo);
        EXPECT_FLOAT_EQ(e->steps[3].x, w.sx);
        EXPECT_FLOAT_EQ(e->steps[3].y, w.sy);
        EXPECT_EQ(e->steps[4].kind, EventStepKind::Custom);
        EXPECT_EQ(e->steps[4].hookId, w.lightHook);
        for (EventStep const& st : e->steps)
        {
            EXPECT_NE(st.kind, EventStepKind::ClearRadius) << "the Lyceum refills; it is never cleared";
            if (st.kind == EventStepKind::Custom)
                EXPECT_TRUE(ObjectiveHookRegistry::Has(st.hookId)) << st.hookId;
        }
        for (B::PoolPoint const& p : B::FLAME_KEEPER_POINTS)
        {
            EXPECT_LT(std::hypot(p.x - w.sx, p.y - w.sy) + 15.0f, B::LYCEUM_KEEPER_SCAN)
                << "keeper point (" << p.x << ", " << p.y << ") is outside the hunt from event " << w.eventId;
            EXPECT_LT(std::hypot(p.x - w.ax, p.y - w.ay) + 15.0f, B::LYCEUM_KEEPER_SCAN)
                << "keeper point (" << p.x << ", " << p.y << ") is outside the hunt from the anchor of event "
                << w.eventId;
        }

        // Move as one: the tank holds between fights for a strung-out party.
        EXPECT_FLOAT_EQ(e->packLeash, B::LYCEUM_PACK_LEASH);
        // The completion scan is room-wide, so a fight that drags the tank off
        // its stand cannot lose the brazier (tr-20261018-190617-15 stalled at
        // 102yd from a lit one with a 40yd scan).
        EXPECT_FLOAT_EQ(e->completeGoRadius, B::LYCEUM_ROOM_SCAN);
    }
    EXPECT_GT(B::LYCEUM_PACK_LEASH, 15.0f) << "a ranged healer trails the tank by 15-20yd";
    EXPECT_LT(B::LYCEUM_PACK_LEASH, 30.0f);

    // The room box holds everything the two events stand on or hunt, and the
    // room scan reaches the far brazier from anywhere in it.
    auto inBox = [&](float x, float y) {
        return x >= B::LYCEUM_BOX_X_MIN && x <= B::LYCEUM_BOX_X_MAX &&
               y >= B::LYCEUM_BOX_Y_MIN && y <= B::LYCEUM_BOX_Y_MAX;
    };
    EXPECT_TRUE(inBox(B::BRAZIER_S_X, B::BRAZIER_S_Y));
    EXPECT_TRUE(inBox(B::BRAZIER_N_X, B::BRAZIER_N_Y));
    EXPECT_TRUE(inBox(B::LYCEUM_ENTRY_X, B::LYCEUM_ENTRY_Y)) << "the south anchor is inside the room";
    EXPECT_GE(B::LYCEUM_ENTRY_Z, B::LYCEUM_BOX_Z_MIN);
    EXPECT_LE(B::LYCEUM_ENTRY_Z, B::LYCEUM_BOX_Z_MAX);
    // Just past the Lyceum door (1311.48, -343.07), on the room side.
    EXPECT_LT(std::hypot(B::LYCEUM_ENTRY_X - 1311.48f, B::LYCEUM_ENTRY_Y + 343.07f), 15.0f);
    EXPECT_LT(B::LYCEUM_ENTRY_Y, -343.07f);
    // The hunt starts at the door: its scan is room-wide.
    EXPECT_FLOAT_EQ(B::LYCEUM_KEEPER_SCAN, B::LYCEUM_ROOM_SCAN);
    for (B::PoolPoint const& p : B::FLAME_KEEPER_POINTS)
    {
        EXPECT_TRUE(inBox(p.x, p.y)) << p.x << ", " << p.y;
        EXPECT_GE(p.z, B::LYCEUM_BOX_Z_MIN);
        EXPECT_LE(p.z, B::LYCEUM_BOX_Z_MAX);
    }
    struct Pt { float x, y; };
    Pt const targets[] = { { 1330.14f, -508.86f },    // south brazier 174744
                           { 1431.13f, -508.94f },    // north brazier 174745
                           { 1389.55f, -555.85f } };  // Golem Room North 170573
    Pt const corners[] = { { B::LYCEUM_BOX_X_MIN, B::LYCEUM_BOX_Y_MIN }, { B::LYCEUM_BOX_X_MIN, B::LYCEUM_BOX_Y_MAX },
                           { B::LYCEUM_BOX_X_MAX, B::LYCEUM_BOX_Y_MIN }, { B::LYCEUM_BOX_X_MAX, B::LYCEUM_BOX_Y_MAX } };
    for (Pt const& t : targets)
        for (Pt const& c : corners)
            EXPECT_LT(std::hypot(t.x - c.x, t.y - c.y), B::LYCEUM_ROOM_SCAN)
                << "(" << t.x << ", " << t.y << ") is out of the room scan from (" << c.x << ", " << c.y << ")";

    // The north event confirms on the Golem door it walks through.
    DungeonEvent const* n = DungeonEventRegistry::Find(B::MAP_ID, B::EVENT_LYCEUM_NORTH);
    ASSERT_NE(n, nullptr);
    ASSERT_EQ(n->steps.size(), 6u);
    EXPECT_EQ(n->steps[5].kind, EventStepKind::WaitForGameObjectState);
    EXPECT_EQ(n->steps[5].goEntry, B::GO_GOLEM_DOOR_N);
    EXPECT_EQ(n->steps[5].wantState, B::GO_STATE_LIT_OR_OPEN);
}

// Deadmines Defias Cannon: walk to the cannon, fire it (Custom hook 2 loots the
// gunpowder from GO 17155 if nobody carries it, then uses it on GO 16398), then
// hold until the Iron Clad Door (16397) opens.
TEST(DungeonEventRegistryTest, DeadminesCannonEventShape)
{
    DungeonEvent const* e = DungeonEventRegistry::Find(36, 1);
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(e->activation, EventActivation::Anchored);
    EXPECT_EQ(e->orderIndex, 3u);  // between Gilnid (2) and Mr. Smite (3)
    EXPECT_TRUE(e->persistent);
    EXPECT_TRUE(e->required);
    // The hook walks the tank to the gunpowder chest and back; the at-objective
    // hold must not cancel that walk.
    EXPECT_TRUE(e->stepsOwnMovement);

    ASSERT_EQ(e->steps.size(), 3u);

    // 1. step onto the cannon.
    EXPECT_EQ(e->steps[0].kind, EventStepKind::MoveTo);
    EXPECT_FLOAT_EQ(e->steps[0].x, -107.56f);

    // 2. fire it (Custom -> FireDefiasCannon hook id 2).
    EXPECT_EQ(e->steps[1].kind, EventStepKind::Custom);
    EXPECT_EQ(e->steps[1].hookId, 2u);
    // The bound covers a slow chest round trip: the ~42yd walk to the chest
    // and back plus the two casts can run past 30s on a bad path.
    EXPECT_EQ(e->steps[1].timeoutMs, 90000u);
    EXPECT_EQ(e->steps[1].timeoutRetries, 2u);  // rewind to step 1, twice, then fail

    // 3. hold until the Iron Clad Door opens (GO_STATE_ACTIVE_ALTERNATIVE).
    EXPECT_EQ(e->steps[2].kind, EventStepKind::WaitForGameObjectState);
    EXPECT_EQ(e->steps[2].goEntry, 16397u);
    EXPECT_EQ(e->steps[2].wantState, 2u);
    EXPECT_EQ(e->steps[2].timeoutMs, 30000u);
}

// Deadmines Defias Cannon, live regression: the Custom step (FireDefiasCannon)
// returns Running on every path that has not fired the cannon, and the realm
// logged it "result 0 elapsed 1266400ms timeout 30000ms" for 21 minutes at the
// Iron Clad Door. Its timeout must rewind the event to the MoveTo onto the
// cannon and retry, a bounded number of times, and then fail the event.
TEST(DungeonEventAdvance, DeadminesCannonCustomTimeoutRewindsThenFails)
{
    DungeonEvent const* e = DungeonEventRegistry::Find(36, 1);
    ASSERT_NE(e, nullptr);
    ASSERT_EQ(e->steps.size(), 3u);
    ASSERT_EQ(e->steps[0].kind, EventStepKind::MoveTo);
    ASSERT_EQ(e->steps[1].kind, EventStepKind::Custom);

    constexpr uint32 kDefaultTimeout = 30000;
    uint32 const timeout = e->steps[1].timeoutMs ? e->steps[1].timeoutMs : kDefaultTimeout;

    // On the Custom step: the MoveTo onto the cannon is already done.
    uint32 now = 1000;
    DungeonEventProgress p = Prog(1, 1, now);

    // Inside its timeout the hook's Running holds.
    EXPECT_EQ(DungeonEventExecutor::Advance(*e, p, StepResult::Running, now + timeout - 1,
                                            kDefaultTimeout),
              EventDriveOutcome::Running);
    EXPECT_EQ(p.stepIndex, 1u);

    // Past it: rewind to the MoveTo (step 0), not a stall.
    now += timeout;
    EXPECT_EQ(DungeonEventExecutor::Advance(*e, p, StepResult::Running, now, kDefaultTimeout),
              EventDriveOutcome::Running)
        << "the first timeout of the cannon step must retry, not stall the run";
    EXPECT_EQ(p.stepIndex, 0u) << "the retry starts from the MoveTo onto the cannon";

    // Keep the hook stuck: MoveTo re-arrives, the Custom step times out again.
    // Bounded: the event must fail within a handful of retries, never hold.
    int rewinds = 1;
    EventDriveOutcome out = EventDriveOutcome::Running;
    for (int i = 0; i < 10 && out == EventDriveOutcome::Running; ++i)
    {
        now += 1000;
        ASSERT_EQ(DungeonEventExecutor::Advance(*e, p, StepResult::Done, now, kDefaultTimeout),
                  EventDriveOutcome::Running);
        ASSERT_EQ(p.stepIndex, 1u);
        now += timeout;
        out = DungeonEventExecutor::Advance(*e, p, StepResult::Running, now, kDefaultTimeout);
        if (out == EventDriveOutcome::Running)
        {
            EXPECT_EQ(p.stepIndex, 0u);
            ++rewinds;
        }
    }
    EXPECT_EQ(out, EventDriveOutcome::Aborted)
        << "once the retries are spent the event ends the run with a reason (#54)";
    EXPECT_EQ(rewinds, 2) << "two retries from the MoveTo, then the failure";
    EXPECT_EQ(p.stepIndex, 1u) << "the failure reports the step that timed out";

    // And it stays failed: a later tick does not quietly start another retry.
    EXPECT_EQ(DungeonEventExecutor::Advance(*e, p, StepResult::Running, now + 5000,
                                            kDefaultTimeout),
              EventDriveOutcome::Aborted);
}

// Deadmines Defias Cannon, live regression (mod-dungeon-clear#39): a slow
// chest round trip false-stalled the step. The ~42yd walk to the chest and
// back plus the two casts can run past the old 30s bound on a bad path; the
// step timed out, and the 3x no-progress watchdog then stalled the run until
// `dc skip`. A round trip longer than 30s but inside the new bound keeps the
// hook's Running holding: no timeout, no rewind, no stall line.
// mod-dungeon-clear#54: a party with no opener for the gunpowder chest never
// fires the cannon. The hook keeps returning Running, so the step's bounded
// retries are what end it, and the event must then END THE RUN with a reason
// within five minutes, never stall for a person nobody sends.
TEST(DungeonEventAdvance, DeadminesWithoutChestOpenerEndsRunWithinFiveMinutes)
{
    DungeonEvent const* e = DungeonEventRegistry::Find(36, 1);
    ASSERT_NE(e, nullptr);
    ASSERT_TRUE(e->abortOnFailure);
    uint32 const timeout = e->steps[1].timeoutMs;

    constexpr uint32 kDefaultTimeout = 30000;
    uint32 const start = 1000;
    uint32 now = start;
    DungeonEventProgress p = Prog(e->id, 1, now);
    EventDriveOutcome out = EventDriveOutcome::Running;
    for (int i = 0; i < 10 && out == EventDriveOutcome::Running; ++i)
    {
        now += timeout;
        out = DungeonEventExecutor::Advance(*e, p, StepResult::Running, now, kDefaultTimeout);
        if (out != EventDriveOutcome::Running)
            break;
        // The retry walks back onto the cannon (a few seconds), then fires again.
        now += 5000;
        ASSERT_EQ(DungeonEventExecutor::Advance(*e, p, StepResult::Done, now, kDefaultTimeout),
                  EventDriveOutcome::Running);
    }
    EXPECT_EQ(out, EventDriveOutcome::Aborted);
    EXPECT_LT(now - start, 5u * 60u * 1000u) << "the run must end within five minutes";
}

// A cannon step the hook reports Blocked ends the run at once (#54).
TEST(DungeonEventAdvance, DeadminesBlockedCannonEndsRunAtOnce)
{
    DungeonEvent const* e = DungeonEventRegistry::Find(36, 1);
    ASSERT_NE(e, nullptr);
    DungeonEventProgress p = Prog(e->id, 1, 1000);
    EXPECT_EQ(DungeonEventExecutor::Advance(*e, p, StepResult::Blocked, 1000, 30000),
              EventDriveOutcome::Aborted);
}

TEST(DungeonEventAdvance, DeadminesCannonSlowChestRoundTripDoesNotStall)
{
    DungeonEvent const* e = DungeonEventRegistry::Find(36, 1);
    ASSERT_NE(e, nullptr);
    ASSERT_EQ(e->steps.size(), 3u);
    ASSERT_EQ(e->steps[1].kind, EventStepKind::Custom);
    uint32 const timeout = e->steps[1].timeoutMs;
    ASSERT_GT(timeout, 30000u) << "the cannon step must outlast a slow chest round trip";

    constexpr uint32 kDefaultTimeout = 30000;
    uint32 const start = 1000;
    DungeonEventProgress p = Prog(1, 1, start);

    // A 60s round trip, driven as the hook's Running over several ticks: past
    // the old bound, inside the new one. The step holds with no rewind and no
    // stall, and the 3x no-progress watchdog does not fire on it either.
    uint32 now = start;
    for (int tick = 0; tick < 6; ++tick)
    {
        now += 10000;
        ASSERT_LT(now - start, timeout);
        EXPECT_EQ(DungeonEventExecutor::Advance(*e, p, StepResult::Running, now,
                                                kDefaultTimeout),
                  EventDriveOutcome::Running)
            << "tick " << tick << ": a slow round trip must not time out";
        EXPECT_EQ(p.stepIndex, 1u) << "tick " << tick << ": no rewind mid round trip";
    }
    EXPECT_EQ(now - start, 60000u);

    // Just inside the bound the hold continues; at the bound the timeout
    // still fires (the bound is real, not removed).
    EXPECT_EQ(DungeonEventExecutor::Advance(*e, p, StepResult::Running, start + timeout - 1,
                                            kDefaultTimeout),
              EventDriveOutcome::Running);
    EXPECT_EQ(p.stepIndex, 1u);
    EXPECT_EQ(DungeonEventExecutor::Advance(*e, p, StepResult::Running, start + timeout,
                                            kDefaultTimeout),
              EventDriveOutcome::Running);
    EXPECT_EQ(p.stepIndex, 0u) << "at the bound the step still rewinds and retries";
}

TEST(DungeonEventAdvance, DeadminesDeadCarrierWaitsForRecoveryWithoutTimingOut)
{
    DungeonEvent const* e = DungeonEventRegistry::Find(36, 1);
    ASSERT_NE(e, nullptr);
    uint32 const timeout = e->steps[1].timeoutMs;
    DungeonEventProgress p = Prog(e->id, 1, 1000);
    ASSERT_TRUE(DungeonEventExecutor::BeginsHookAttempt(p));

    // Resurrection may take longer than the cannon step and its watchdog.
    EXPECT_EQ(DungeonEventExecutor::Advance(*e, p, StepResult::WaitingForRecovery,
                                            1000 + timeout * 4, 30000),
              EventDriveOutcome::Running);
    EXPECT_EQ(p.stepIndex, 1u);
    EXPECT_EQ(p.timeoutRewinds, 0u);
    EXPECT_FALSE(DungeonEventExecutor::BeginsHookAttempt(p));

    EXPECT_EQ(DungeonEventExecutor::Advance(*e, p, StepResult::WaitingForRecovery,
                                            1000 + timeout * 5, 30000),
              EventDriveOutcome::Running);
    EXPECT_FALSE(DungeonEventExecutor::BeginsHookAttempt(p))
        << "a death wait must not repeat the same reason every tick";

    // The first live tick gets a full attempt to bring the carrier back.
    EXPECT_EQ(DungeonEventExecutor::Advance(*e, p, StepResult::Running,
                                            1000 + timeout * 5 + 1, 30000),
              EventDriveOutcome::Running);
    EXPECT_EQ(p.stepIndex, 1u);
}

// The cannon hook logs its Running reason once per change, remembered on the
// run state. That memory must not outlive the attempt: a retry after a timeout
// rewind that hits the same reason (still no cast) has to say so again, or the
// retry is as silent as the 21-minute hold was. Drive clears it whenever
// BeginsHookAttempt reports a new attempt at the Custom step.
TEST(DungeonEventAdvance, DeadminesCannonRetryIsANewHookAttempt)
{
    DungeonEvent const* e = DungeonEventRegistry::Find(36, 1);
    ASSERT_NE(e, nullptr);
    constexpr uint32 kDefaultTimeout = 30000;
    uint32 const timeout = e->steps[1].timeoutMs;

    uint32 now = 1000;
    DungeonEventProgress p = Prog(1, 0, now);

    // MoveTo onto the cannon arrives: the first tick on the Custom step is a new
    // attempt, every later tick of the same attempt is not.
    now += 500;
    ASSERT_EQ(DungeonEventExecutor::Advance(*e, p, StepResult::Done, now, kDefaultTimeout),
              EventDriveOutcome::Running);
    ASSERT_EQ(p.stepIndex, 1u);
    EXPECT_TRUE(DungeonEventExecutor::BeginsHookAttempt(p));
    EXPECT_FALSE(DungeonEventExecutor::BeginsHookAttempt(p));
    EXPECT_EQ(DungeonEventExecutor::Advance(*e, p, StepResult::Running, now + 1000,
                                            kDefaultTimeout),
              EventDriveOutcome::Running);
    EXPECT_FALSE(DungeonEventExecutor::BeginsHookAttempt(p));

    // Timeout -> rewind to the MoveTo -> back onto the Custom step: a new attempt.
    now += timeout;
    ASSERT_EQ(DungeonEventExecutor::Advance(*e, p, StepResult::Running, now, kDefaultTimeout),
              EventDriveOutcome::Running);
    ASSERT_EQ(p.stepIndex, 0u);
    now += 500;
    ASSERT_EQ(DungeonEventExecutor::Advance(*e, p, StepResult::Done, now, kDefaultTimeout),
              EventDriveOutcome::Running);
    ASSERT_EQ(p.stepIndex, 1u);
    EXPECT_TRUE(DungeonEventExecutor::BeginsHookAttempt(p))
        << "the retry must log its reason afresh, not inherit the timed-out attempt's";
    EXPECT_FALSE(DungeonEventExecutor::BeginsHookAttempt(p));

    // A lone Custom step (no MoveTo, rewinds onto itself at step 0) still counts
    // as a new attempt: the rewind re-stamps stepStartMs.
    DungeonEvent lone = EventBuilder(0, 2, "e").Custom(7).Timeout(5000).RetryOnTimeout(1).Build();
    DungeonEventProgress q = Prog(2, 0, 0);
    EXPECT_TRUE(DungeonEventExecutor::BeginsHookAttempt(q));
    ASSERT_EQ(DungeonEventExecutor::Advance(lone, q, StepResult::Running, 5000, 30000),
              EventDriveOutcome::Running);
    ASSERT_EQ(q.stepIndex, 0u);
    EXPECT_TRUE(DungeonEventExecutor::BeginsHookAttempt(q));
}

TEST(DungeonEventAdvance, DeadminesRefusedCannonUseReportsOnEachBoundedAttempt)
{
    using namespace DcDefiasGunpowder;

    DungeonEvent const* e = DungeonEventRegistry::Find(36, 1);
    ASSERT_NE(e, nullptr);
    ASSERT_EQ(e->steps[1].kind, EventStepKind::Custom);
    uint32 const timeout = e->steps[1].timeoutMs;
    ASSERT_GT(timeout, 0u);

    uint32 now = 1000;
    DungeonEventProgress p = Prog(e->id, 1, now);
    std::uint8_t reason = 0;
    for (uint32 attempt = 0; attempt <= e->steps[1].timeoutRetries; ++attempt)
    {
        ASSERT_TRUE(DungeonEventExecutor::BeginsHookAttempt(p));
        reason = 0;  // Drive clears the hook's last report at each new attempt.
        std::uint8_t const refused = ReportCode(Action::UseOnCannon, true, reason);
        EXPECT_NE(refused, reason) << "the refused item use needs a reason line";
        EXPECT_NE(refused & REPORT_CAST_REFUSED, 0u);
        reason = refused;
        EXPECT_EQ(ReportCode(Action::UseOnCannon, true, reason), reason)
            << "the same refusal on the next tick must not repeat the line";

        EXPECT_EQ(DungeonEventExecutor::Advance(*e, p, StepResult::Running,
                                                now + timeout - 1, timeout),
                  EventDriveOutcome::Running);
        EXPECT_EQ(p.stepIndex, 1u);
        EXPECT_FALSE(DungeonEventExecutor::BeginsHookAttempt(p));

        now += timeout;
        EventDriveOutcome const outcome =
            DungeonEventExecutor::Advance(*e, p, StepResult::Running, now, timeout);
        if (attempt == e->steps[1].timeoutRetries)
        {
            EXPECT_EQ(outcome, EventDriveOutcome::Aborted);
            EXPECT_EQ(p.stepIndex, 1u);
            break;
        }

        ASSERT_EQ(outcome, EventDriveOutcome::Running);
        ASSERT_EQ(p.stepIndex, 0u) << "retry must reapproach the cannon";
        now += 1;
        ASSERT_EQ(DungeonEventExecutor::Advance(*e, p, StepResult::Done, now, timeout),
                  EventDriveOutcome::Running);
        ASSERT_EQ(p.stepIndex, 1u);
    }
}

TEST(EventBuilderTest, RetryOnTimeoutTagsOnlyTheStepItFollows)
{
    DungeonEvent e = EventBuilder(0, 1, "e")
                         .MoveTo(1.0f, 2.0f, 3.0f, 5.0f)
                         .Custom(7)
                         .Timeout(20000)
                         .RetryOnTimeout(3)
                         .WaitForGOState(100, 2, 8000)
                         .Build();
    ASSERT_EQ(e.steps.size(), 3u);
    EXPECT_EQ(e.steps[0].timeoutRetries, 0u);
    EXPECT_EQ(e.steps[1].timeoutRetries, 3u);
    EXPECT_EQ(e.steps[1].timeoutMs, 20000u);
    EXPECT_EQ(e.steps[2].timeoutRetries, 0u);
}

TEST(DungeonEventAdvance, TimeoutRewindGoesToNearestPrecedingMoveTo)
{
    // Two MoveTos ahead of the Custom step: the retry re-walks only the last one,
    // the leg that actually puts the bot where the hook works.
    DungeonEvent ev = EventBuilder(0, 1, "e")
                          .MoveTo(0.0f, 0.0f, 0.0f, 5.0f)
                          .UseGO(100, 10.0f)
                          .MoveTo(1.0f, 0.0f, 0.0f, 5.0f)
                          .Custom(7)
                          .Timeout(5000)
                          .RetryOnTimeout(1)
                          .Build();
    DungeonEventProgress p = Prog(1, 3, 0);
    EXPECT_EQ(DungeonEventExecutor::Advance(ev, p, StepResult::Running, 5000, 30000),
              EventDriveOutcome::Running);
    EXPECT_EQ(p.stepIndex, 2u);
    EXPECT_EQ(p.stepStartMs, 5000u);

    // No MoveTo before it at all: the retry restarts the event from step 0.
    DungeonEvent lone = EventBuilder(0, 2, "e").Custom(7).Timeout(5000).RetryOnTimeout(1).Build();
    DungeonEventProgress q = Prog(2, 0, 0);
    EXPECT_EQ(DungeonEventExecutor::Advance(lone, q, StepResult::Running, 5000, 30000),
              EventDriveOutcome::Running);
    EXPECT_EQ(q.stepIndex, 0u);
    EXPECT_EQ(DungeonEventExecutor::Advance(lone, q, StepResult::Running, 10000, 30000),
              EventDriveOutcome::Stalled);
}

TEST(DungeonEventAdvance, CustomStepWithoutRetriesStillFailsOnFirstTimeout)
{
    // The rewind is opt-in: every other Custom step keeps its old behaviour.
    DungeonEvent ev = EventBuilder(0, 1, "e")
                          .MoveTo(0.0f, 0.0f, 0.0f, 5.0f)
                          .Custom(7)
                          .Build();
    DungeonEventProgress p = Prog(1, 1, 0);
    EXPECT_EQ(DungeonEventExecutor::Advance(ev, p, StepResult::Running, 30000, 30000),
              EventDriveOutcome::Stalled);
    EXPECT_EQ(p.stepIndex, 1u);
}

// Wailing Caverns drop to Lord Serpentis: settle on the lip, then jump the
// off-mesh gap onto Serpentis's shelf. Persistent (the drop is one-way; a rewind
// would walk back to the now-unreachable lip).
TEST(DungeonEventRegistryTest, WailingCavernsSerpentisDropEventShape)
{
    DungeonEvent const* e = DungeonEventRegistry::Find(43, 1);
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(e->activation, EventActivation::Anchored);
    EXPECT_EQ(e->orderIndex, 5u);  // shared with Serpentis (bit 5)
    EXPECT_TRUE(e->persistent);
    EXPECT_TRUE(e->required);

    ASSERT_EQ(e->steps.size(), 2u);

    // 1. settle on the jump lip.
    EXPECT_EQ(e->steps[0].kind, EventStepKind::MoveTo);
    EXPECT_FLOAT_EQ(e->steps[0].x, -290.65567f);
    EXPECT_FLOAT_EQ(e->steps[0].radius, 3.0f);

    // 2. leap onto the landing shelf.
    EXPECT_EQ(e->steps[1].kind, EventStepKind::Jump);
    EXPECT_FLOAT_EQ(e->steps[1].x, -285.45773f);
    EXPECT_FLOAT_EQ(e->steps[1].y, 4.021016f);
    EXPECT_FLOAT_EQ(e->steps[1].z, -63.919395f);
    EXPECT_FLOAT_EQ(e->steps[1].radius, 5.0f);
}

// Wailing Caverns return-fall (event 3): off Verdan's shelf down the narrow hole
// to the lower caverns. Settle on the lip, then DropInHole — glide over the open
// shaft mouth and MoveFall pure-vertical into the water. Persistent (the drop is
// one-way; a rewind would walk back to the now-unreachable lip).
TEST(DungeonEventRegistryTest, WailingCavernsReturnFallEventShape)
{
    DungeonEvent const* e = DungeonEventRegistry::Find(43, 3);
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(e->activation, EventActivation::Anchored);
    EXPECT_EQ(e->orderIndex, 7u);  // after Verdan (6), before the escort (also 7)
    EXPECT_TRUE(e->persistent);
    EXPECT_TRUE(e->required);

    ASSERT_EQ(e->steps.size(), 2u);

    // 1. settle on the lip (so stepIndex reaches 1, the persistence sticky).
    EXPECT_EQ(e->steps[0].kind, EventStepKind::MoveTo);
    EXPECT_FLOAT_EQ(e->steps[0].x, -55.89f);
    EXPECT_FLOAT_EQ(e->steps[0].radius, 4.0f);

    // 2. drop: x/y/z is the over-hole nudge target; landX/Y/Z the deep-floor
    //    landing the leader falls onto and the followers teleport to.
    EventStep const& drop = e->steps[1];
    EXPECT_EQ(drop.kind, EventStepKind::DropInHole);
    EXPECT_FLOAT_EQ(drop.x, -49.5f);
    EXPECT_FLOAT_EQ(drop.y, 47.6f);
    EXPECT_FLOAT_EQ(drop.z, -29.0f);
    EXPECT_FLOAT_EQ(drop.landX, -49.5f);
    EXPECT_FLOAT_EQ(drop.landY, 47.6f);
    EXPECT_FLOAT_EQ(drop.landZ, -105.83f);
}

// The Slave Pens (547) post-Mennu drop: a single TeleportParty step that
// relocates the whole party across a one-way navmesh break (ramp ledge -> lower
// level). Anchored on the ledge objective, NOT persistent (the teleport is one
// synchronous tick, idempotent on restart). x/y/z is the ledge checkpoint;
// landX/Y/Z the lower landing the party is teleported to.
TEST(DungeonEventRegistryTest, SlavePensDropDownEventShape)
{
    DungeonEvent const* e = DungeonEventRegistry::Find(547, 1);
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(e->activation, EventActivation::Anchored);
    EXPECT_EQ(e->orderIndex, 1u);  // between Mennu (bit 0) and Rokmar (bit 1)
    EXPECT_FALSE(e->persistent);
    EXPECT_TRUE(e->required);

    ASSERT_EQ(e->steps.size(), 1u);
    EventStep const& tp = e->steps[0];
    EXPECT_EQ(tp.kind, EventStepKind::TeleportParty);
    EXPECT_FLOAT_EQ(tp.x, -186.52f);
    EXPECT_FLOAT_EQ(tp.y, -412.79f);
    EXPECT_FLOAT_EQ(tp.z, 55.32f);
    EXPECT_FLOAT_EQ(tp.landX, -209.02f);
    EXPECT_FLOAT_EQ(tp.landY, -384.32f);
    EXPECT_FLOAT_EQ(tp.landZ, 8.53f);
    // Gate radius is generous so the objective arrival always satisfies it (no
    // mid-ramp teleport). Must comfortably exceed the objective's 6yd arrive
    // radius.
    EXPECT_GT(tp.radius, 6.0f);

    // Anchored, so it is not in the map's conditional set.
    EXPECT_TRUE(DungeonEventRegistry::Conditional(547).empty());
}

// The Underbog (546) post-Ghaz'an drop: a TWO-hop TeleportParty with a 10s pause
// between, relocating the party down a tiered navmesh break (upper ledge -> mid
// landing -> lower landing). Anchored on the ledge objective and PERSISTENT (the
// first hop moves the leader far from the anchor, so the at-objective trigger
// must stay sticky for the Wait + second hop to run).
TEST(DungeonEventRegistryTest, UnderbogDropDownEventShape)
{
    DungeonEvent const* e = DungeonEventRegistry::Find(546, 1);
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(e->activation, EventActivation::Anchored);
    EXPECT_EQ(e->orderIndex, 2u);  // between Ghaz'an (bit 1) and Swamplord (bit 2)
    EXPECT_TRUE(e->persistent);
    EXPECT_TRUE(e->required);

    ASSERT_EQ(e->steps.size(), 3u);

    // Hop 1: upper ledge -> mid landing.
    EventStep const& hop1 = e->steps[0];
    EXPECT_EQ(hop1.kind, EventStepKind::TeleportParty);
    EXPECT_FLOAT_EQ(hop1.x, 274.72f);
    EXPECT_FLOAT_EQ(hop1.y, -462.60f);
    EXPECT_FLOAT_EQ(hop1.z, 81.37f);
    EXPECT_FLOAT_EQ(hop1.landX, 333.63f);
    EXPECT_FLOAT_EQ(hop1.landY, -471.46f);
    EXPECT_FLOAT_EQ(hop1.landZ, 52.10f);
    EXPECT_GT(hop1.radius, 6.0f);  // comfortably exceeds the 6yd objective arrive

    // Pause between hops.
    EventStep const& wait = e->steps[1];
    EXPECT_EQ(wait.kind, EventStepKind::Wait);
    EXPECT_EQ(wait.durationMs, 10000u);

    // Hop 2: mid landing (the prior hop's landing, now the checkpoint) -> lower.
    EventStep const& hop2 = e->steps[2];
    EXPECT_EQ(hop2.kind, EventStepKind::TeleportParty);
    EXPECT_FLOAT_EQ(hop2.x, 333.63f);
    EXPECT_FLOAT_EQ(hop2.y, -471.46f);
    EXPECT_FLOAT_EQ(hop2.z, 52.10f);
    EXPECT_FLOAT_EQ(hop2.landX, 355.71f);
    EXPECT_FLOAT_EQ(hop2.landY, -471.68f);
    EXPECT_FLOAT_EQ(hop2.landZ, 24.32f);

    // Anchored, so it is not itself in the map's conditional set — which is not
    // empty: 546 also carries the conditional "Send Ghaz'an up to his platform".
    for (DungeonEvent const* c : DungeonEventRegistry::Conditional(546))
        EXPECT_NE(c->id, 1u) << "the drop-down chain must stay Anchored";
}

// Stratholme (329) dead-side "Baron run": the persistent Slaughterhouse chain
// (eventId 4), anchored at Ramstein's DBC bit 11 (after the ziggurats + Barthilas,
// before Baron 12). Abominations+Ramstein (one ClearRadius) -> wait+clear undead
// wave (ClearRadius) -> wait+kill guard wave (KillCreatureEngage, since the
// guards post far off and a bot-centred ClearRadius can't see them) -> gate on
// the Baron door opening. Slaughter progress isn't exposed via GetData, so the
// phase barriers are the monotonic doors (combat-gap proof), not transient
// creature checks.
TEST(DungeonEventRegistryTest, StratholmeSlaughterhouseEventShape)
{
    DungeonEvent const* e = DungeonEventRegistry::Find(329, 4);
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(e->activation, EventActivation::Anchored);
    EXPECT_EQ(e->orderIndex, 11u);  // Ramstein's bit, between Barthilas (10) and Baron (12)
    EXPECT_TRUE(e->persistent);
    EXPECT_TRUE(e->required);

    ASSERT_EQ(e->steps.size(), 9u);

    // 1. clear the hall of the pre-spawned abominations (bulk).
    EXPECT_EQ(e->steps[0].kind, EventStepKind::ClearRadius);
    EXPECT_TRUE(e->steps[0].engage);
    EXPECT_FLOAT_EQ(e->steps[0].x, 4032.0f);
    EXPECT_FLOAT_EQ(e->steps[0].y, -3415.0f);

    // 1b/1c. actively seek any straggler abomination the centre clear couldn't
    //    reach (Bile Spewer 10416 / Venom Belcher 10417) — a bot-centred,
    //    reachability-filtered ClearRadius can leave far ones, and Ramstein spawns
    //    only when EVERY abomination dies (issue #5).
    EXPECT_EQ(e->steps[1].kind, EventStepKind::KillCreature);
    EXPECT_TRUE(e->steps[1].engage);
    EXPECT_EQ(e->steps[1].creatureEntry, 10416u);
    EXPECT_EQ(e->steps[2].kind, EventStepKind::KillCreature);
    EXPECT_TRUE(e->steps[2].engage);
    EXPECT_EQ(e->steps[2].creatureEntry, 10417u);

    // 1d. all abominations dead -> seek + kill the summoned Ramstein (10439).
    EXPECT_EQ(e->steps[3].kind, EventStepKind::KillCreature);
    EXPECT_TRUE(e->steps[3].engage);
    EXPECT_EQ(e->steps[3].creatureEntry, 10439u);

    // 2. wave 1: gate on the side gate Ramstein's death opens (monotonic), then
    //    ClearRadius whatever of the wave is left. NOT WaitForSpawn(Mindless
    //    11030): that needs an out-of-combat tick while the wave is alive, and the
    //    wave holds the party in combat until it is dead — five of five failures
    //    in sk-20261003-174711 sat on it with the wave long gone.
    EXPECT_EQ(e->steps[4].kind, EventStepKind::WaitForGameObjectState);
    EXPECT_EQ(e->steps[4].goEntry, 175358u);
    EXPECT_EQ(e->steps[4].wantState, 0u);
    EXPECT_GT(e->steps[4].radius, 75.0f);  // ~75yd west of the hall centre
    EXPECT_EQ(e->steps[5].kind, EventStepKind::ClearRadius);

    // 3. wave 2: wait for the black guards, then actively seek+kill them
    //    (KillCreatureEngage) — they post far off, so a bot-centred ClearRadius
    //    can't see them.
    EXPECT_EQ(e->steps[6].kind, EventStepKind::WaitForSpawn);
    EXPECT_EQ(e->steps[6].creatureEntry, 10394u);
    EXPECT_EQ(e->steps[7].kind, EventStepKind::KillCreature);
    EXPECT_EQ(e->steps[7].creatureEntry, 10394u);

    // 4. monotonic completion gate: the Baron door (175796) opens when the guards
    //    die. GO_STATE_ACTIVE (0) = open.
    EXPECT_EQ(e->steps[8].kind, EventStepKind::WaitForGameObjectState);
    EXPECT_EQ(e->steps[8].goEntry, 175796u);
    EXPECT_EQ(e->steps[8].wantState, 0u);
    EXPECT_GT(e->steps[8].radius, 100.0f);  // reaches the door from across the hall

    // ...and the same door completes the whole chain from ANY step: the party
    // fights these waves reactively (outside the arrival radius, with the event
    // engine dormant in combat), so the chain must converge however far the
    // world ran ahead of it.
    EXPECT_EQ(e->completeGoEntry, 175796u);
    EXPECT_EQ(e->completeGoState, 0u);
    EXPECT_GT(e->completeGoRadius, 100.0f);
}

// Stratholme (329) live side: Grand Crusader Dathrohan -> Balnazzar (eventId 5),
// anchored at the Dathrohan objective (bit 6, after Galford). Balnazzar (10813)
// has no spawn — he is Dathrohan (10812) after an UpdateEntry at 40% HP — so two
// KillCreatureEngage steps: pull 10812 (Done when he transforms away), then hold
// on 10813 until he's dead. Non-persistent: both steps are idempotent kill-gates.
TEST(DungeonEventRegistryTest, StratholmeDathrohanBalnazzarEventShape)
{
    DungeonEvent const* e = DungeonEventRegistry::Find(329, 5);
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(e->activation, EventActivation::Anchored);
    EXPECT_EQ(e->orderIndex, 6u);  // Balnazzar's DBC bit, right after Galford (5)
    EXPECT_FALSE(e->persistent);
    EXPECT_TRUE(e->required);

    ASSERT_EQ(e->steps.size(), 2u);

    // 1. seek + engage Dathrohan; Done once he UpdateEntry's away (no live 10812).
    EXPECT_EQ(e->steps[0].kind, EventStepKind::KillCreature);
    EXPECT_TRUE(e->steps[0].engage);
    EXPECT_EQ(e->steps[0].creatureEntry, 10812u);

    // 2. finish the transformed Balnazzar; Done when 10813 is dead.
    EXPECT_EQ(e->steps[1].kind, EventStepKind::KillCreature);
    EXPECT_TRUE(e->steps[1].engage);
    EXPECT_EQ(e->steps[1].creatureEntry, 10813u);
}

// The three ziggurat acolyte clears (eventIds 1/2/3) are conditional events
// (conditions 5/6/7) that fire when a ziggurat door is open but the chamber not
// yet cleared: a ClearRadius of the acolyte chamber, then the crystal-repair
// hook (44/45/46) that holds until the state reads 2. Latching on the clear
// alone hid a spent Ash'ari Crystal (state stuck at 1, Slaughter Square gates
// shut forever — tr-20261003-200149-149). Timmy's pre-clear (id 6) stays a
// single ClearRadius.
TEST(DungeonEventConditional, StratholmeZigguratAcolyteEvents)
{
    std::vector<DungeonEvent const*> str = DungeonEventRegistry::Conditional(329);
    // the 3 ziggurats + Timmy's pack pre-clear (id 6) + the trap-alley pit rescue
    // (id 7, t/TestStratTrapAlley); the Slaughterhouse is anchored
    ASSERT_EQ(str.size(), 5u);
    for (DungeonEvent const* e : str)
    {
        if (e->id == 7)
            continue;
        EXPECT_EQ(e->activation, EventActivation::Conditional);
        EXPECT_TRUE(e->required);
        ASSERT_FALSE(e->steps.empty());
        EXPECT_EQ(e->steps[0].kind, EventStepKind::ClearRadius);
        EXPECT_TRUE(e->steps[0].engage);
    }
    EXPECT_EQ(DungeonEventRegistry::Find(329, 6)->steps.size(), 1u);

    struct Zig { uint32 eventId; uint32 hookId; };
    for (Zig const z : { Zig{ 1, 44 }, Zig{ 2, 45 }, Zig{ 3, 46 } })
    {
        DungeonEvent const* e = DungeonEventRegistry::Find(329, z.eventId);
        ASSERT_NE(e, nullptr);
        ASSERT_EQ(e->steps.size(), 2u);
        EXPECT_EQ(e->steps[1].kind, EventStepKind::Custom);
        EXPECT_EQ(e->steps[1].hookId, z.hookId);
        EXPECT_TRUE(ObjectiveHookRegistry::Has(z.hookId));
    }

    // event id N maps to condition N+4 (1->5, 2->6, 3->7).
    for (uint32 id : {1u, 2u, 3u})
    {
        DungeonEvent const* e = DungeonEventRegistry::Find(329, id);
        ASSERT_NE(e, nullptr);
        EXPECT_TRUE(static_cast<bool>(e->condition));
    }

    // Each acolyte clear sorts in the panel just before the next anchor (so it
    // renders right after the boss whose door it follows, not dumped at the end):
    // zig1 -> before Nerub'enkan, zig2 -> before Maleki, zig3 -> before the
    // Slaughterhouse objective.
    EXPECT_EQ(DungeonEventRegistry::Find(329, 1)->panelGatesBossEntry, 10437u);
    EXPECT_EQ(DungeonEventRegistry::Find(329, 2)->panelGatesBossEntry, 10438u);
    EXPECT_EQ(DungeonEventRegistry::Find(329, 3)->panelGatesBossEntry,
              BossRosterRegistry::ObjectiveEntry(1));

    // Timmy's pre-clear (id 6) is conditional too and sorts in the panel just
    // before Timmy himself (10808).
    DungeonEvent const* timmy = DungeonEventRegistry::Find(329, 6);
    ASSERT_NE(timmy, nullptr);
    EXPECT_EQ(timmy->activation, EventActivation::Conditional);
    EXPECT_TRUE(static_cast<bool>(timmy->condition));
    EXPECT_EQ(timmy->panelGatesBossEntry, 10808u);

    // These are NOT room-aggro pre-clears (ClearRadius, not KillCreature(0)).
    EXPECT_FALSE(DungeonEventRegistry::HasRoomAggroEvent(329));
}

// Uldaman (70): the Ironaya seal — a conditional event that clears the
// antechamber, uses the keystone, then waits for the Seal of Khaz'Mul to open.
TEST(DungeonEventConditional, UldamanIronayaSeal)
{
    DungeonEvent const* e = DungeonEventRegistry::Find(70, 1);
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(e->activation, EventActivation::Conditional);
    EXPECT_TRUE(static_cast<bool>(e->condition));
    EXPECT_TRUE(e->required);
    EXPECT_FALSE(e->repeatable);

    ASSERT_EQ(e->steps.size(), 4u);
    EXPECT_EQ(e->steps[0].kind, EventStepKind::ClearRadius);
    EXPECT_TRUE(e->steps[0].engage);
    EXPECT_EQ(e->steps[1].kind, EventStepKind::MoveTo);
    EXPECT_EQ(e->steps[2].kind, EventStepKind::UseGameObject);
    EXPECT_EQ(e->steps[2].goEntry, 124371u);            // the Keystone
    EXPECT_EQ(e->steps[3].kind, EventStepKind::WaitForGameObjectState);
    EXPECT_EQ(e->steps[3].goEntry, 124372u);            // the Seal of Khaz'Mul
    EXPECT_EQ(e->steps[3].wantState, 0u);               // GO_STATE_ACTIVE (open)

    // Uldaman has ONE conditional event (the Ironaya seal — its antechamber has
    // live Stonevault trash whose ClearRadius seek walks the tank in). The Altar
    // of the Keepers and Altar of Archaedas are ANCHORED events on roster
    // objectives instead (the halls are dormant immune statues with nothing to
    // seek, so a conditional gate can't navigate the tank in). NO room-aggro
    // pre-clear (the seal is a multi-step ClearRadius, not the lone
    // KillCreature(0) shape).
    EXPECT_EQ(DungeonEventRegistry::Conditional(70).size(), 1u);
    EXPECT_FALSE(DungeonEventRegistry::IsRoomAggroPreClear(*e));
    EXPECT_FALSE(DungeonEventRegistry::HasRoomAggroEvent(70));
}

// Hellfire Ramparts (543): the "Approach Vazruden" event — a CONDITIONAL +
// REPEATABLE single MoveTo that walks the tank onto the lower platform between
// the two Hellfire Sentries, whose deaths fly the summoned final boss down.
// Same summon-boss shape as RFD's "Approach Tuten'kash": the real boss (17537)
// is a TempSummon invisible to the live-boss spawn-store scan, so the repeatable
// MoveTo holds the tank on the trigger until aggro lands. Folded under Vazruden
// in the panel.
TEST(DungeonEventConditional, HellfireRampartsApproachVazruden)
{
    DungeonEvent const* e = DungeonEventRegistry::Find(543, 1);
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(e->activation, EventActivation::Conditional);
    EXPECT_TRUE(static_cast<bool>(e->condition));
    EXPECT_TRUE(e->repeatable);
    EXPECT_EQ(e->panelGatesBossEntry, 17537u);  // folded under Vazruden

    ASSERT_EQ(e->steps.size(), 1u);
    EXPECT_EQ(e->steps[0].kind, EventStepKind::MoveTo);
    EXPECT_FLOAT_EQ(e->steps[0].x, -1378.0f);
    EXPECT_FLOAT_EQ(e->steps[0].y, 1718.0f);
    EXPECT_FLOAT_EQ(e->steps[0].radius, 6.0f);

    // It is the map's only conditional event, and not a room-aggro pre-clear.
    EXPECT_EQ(DungeonEventRegistry::Conditional(543).size(), 1u);
    EXPECT_FALSE(DungeonEventRegistry::IsRoomAggroPreClear(*e));
}

// Blood Furnace (542): Broggok's cell-door event — two CONDITIONAL + REPEATABLE
// events. Event 1 (condition 17) Use()s the "Cell Door Lever" once boss-nav has
// parked the tank by it, starting the four cell waves; event 2 (condition 18)
// holds the tank at the lever spot through the waves until the rear gate opens
// and Broggok becomes attackable. Both folded under Broggok in the panel.
TEST(DungeonEventConditional, BloodFurnaceBroggokCellDoor)
{
    DungeonEvent const* lever = DungeonEventRegistry::Find(542, 1);
    ASSERT_NE(lever, nullptr);
    EXPECT_EQ(lever->activation, EventActivation::Conditional);
    EXPECT_TRUE(static_cast<bool>(lever->condition));
    EXPECT_TRUE(lever->repeatable);
    EXPECT_EQ(lever->panelGatesBossEntry, 17380u);   // folded under Broggok

    ASSERT_EQ(lever->steps.size(), 1u);
    EXPECT_EQ(lever->steps[0].kind, EventStepKind::UseGameObject);
    EXPECT_EQ(lever->steps[0].goEntry, 181982u);     // Cell Door Lever
    EXPECT_FLOAT_EQ(lever->steps[0].radius, 35.0f);

    DungeonEvent const* hold = DungeonEventRegistry::Find(542, 2);
    ASSERT_NE(hold, nullptr);
    EXPECT_EQ(hold->activation, EventActivation::Conditional);
    EXPECT_TRUE(static_cast<bool>(hold->condition));
    EXPECT_TRUE(hold->repeatable);
    EXPECT_EQ(hold->panelGatesBossEntry, 17380u);    // folded under Broggok

    ASSERT_EQ(hold->steps.size(), 1u);
    EXPECT_EQ(hold->steps[0].kind, EventStepKind::MoveTo);
    EXPECT_FLOAT_EQ(hold->steps[0].x, 456.56f);
    EXPECT_FLOAT_EQ(hold->steps[0].y, 54.35f);
    EXPECT_FLOAT_EQ(hold->steps[0].radius, 6.0f);

    // Two conditional events on the map, neither a room-aggro pre-clear.
    EXPECT_EQ(DungeonEventRegistry::Conditional(542).size(), 2u);
    EXPECT_FALSE(DungeonEventRegistry::IsRoomAggroPreClear(*lever));
    EXPECT_FALSE(DungeonEventRegistry::IsRoomAggroPreClear(*hold));
}

// Uldaman (70): the Altar of the Keepers — an ANCHORED event on roster objective
// OBJ(1). Boss-nav delivers the tank into the hall; the event clears the live
// trash (Stewards / Earthen), centres on the altar, fires the SEND_EVENT to
// awaken the 4 stoned keepers, kills them, then waits for the temple door.
// Persistent so the multi-keeper fight can't rewind it.
TEST(DungeonEventAnchored, UldamanStoneKeepers)
{
    DungeonEvent const* e = DungeonEventRegistry::Find(70, 2);
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(e->activation, EventActivation::Anchored);
    EXPECT_TRUE(e->required);
    EXPECT_TRUE(e->persistent);

    ASSERT_EQ(e->steps.size(), 5u);
    EXPECT_EQ(e->steps[0].kind, EventStepKind::ClearRadius);  // clear live hall trash
    EXPECT_TRUE(e->steps[0].engage);
    EXPECT_EQ(e->steps[1].kind, EventStepKind::MoveTo);
    EXPECT_EQ(e->steps[2].kind, EventStepKind::CastSpell);
    EXPECT_EQ(e->steps[2].spellId, 11568u);              // Altar of The Keepers SEND_EVENT
    EXPECT_EQ(e->steps[3].kind, EventStepKind::KillCreature);
    EXPECT_EQ(e->steps[3].creatureEntry, 4857u);         // Stone Keeper
    EXPECT_FALSE(e->steps[3].engage);                    // plain gate (party auto-aggros)
    EXPECT_EQ(e->steps[4].kind, EventStepKind::WaitForGameObjectState);
    EXPECT_EQ(e->steps[4].goEntry, 124367u);             // temple door
    EXPECT_EQ(e->steps[4].wantState, 0u);                // GO_STATE_ACTIVE (open)
}

// Uldaman (70): the Altar of Archaedas — an ANCHORED event on roster objective
// OBJ(2). Boss-nav delivers the tank onto the altar, this fires its SEND_EVENT to
// wake the stoned final boss, and the boss pull then kills him.
TEST(DungeonEventAnchored, UldamanArchaedasAltar)
{
    DungeonEvent const* e = DungeonEventRegistry::Find(70, 3);
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(e->activation, EventActivation::Anchored);
    EXPECT_TRUE(e->required);

    ASSERT_EQ(e->steps.size(), 2u);
    EXPECT_EQ(e->steps[0].kind, EventStepKind::MoveTo);
    EXPECT_EQ(e->steps[1].kind, EventStepKind::CastSpell);
    EXPECT_EQ(e->steps[1].spellId, 10340u);             // Altar of Archaedas SEND_EVENT
}

// Garrison MoveTo (MoveToHoldUntilSpawn): a MoveTo step carrying a spawn-gate
// creature, so the executor holds at the point until that creature is up.
TEST(DungeonEventBuilderTest, MoveToHoldUntilSpawn)
{
    DungeonEvent e = EventBuilder(1, 1, "e")
                         .MoveTo(1.0f, 2.0f, 3.0f, 5.0f)
                         .MoveToHoldUntilSpawn(4.0f, 5.0f, 6.0f, 8.0f, /*until*/ 7275)
                         .Build();
    ASSERT_EQ(e.steps.size(), 2u);
    EXPECT_EQ(e.steps[0].kind, EventStepKind::MoveTo);
    EXPECT_EQ(e.steps[0].creatureEntry, 0u);  // plain MoveTo, no gate
    EXPECT_EQ(e.steps[1].kind, EventStepKind::MoveTo);
    EXPECT_EQ(e.steps[1].creatureEntry, 7275u);  // garrison gate
    EXPECT_TRUE(e.steps[1].wantAlive);
    EXPECT_EQ(e.steps[1].instanceDataId, -1);  // no instance gate on the spawn variant
}

// Garrison MoveTo, instance-data variant: a MoveTo carrying a monotonic phase
// gate (GetData(id) >= min), preferred for content the party kills mid-combat.
TEST(DungeonEventBuilderTest, MoveToHoldUntilInstanceData)
{
    DungeonEvent e = EventBuilder(1, 1, "e")
                         .MoveToHoldUntilInstanceData(1.0f, 2.0f, 3.0f, 10.0f,
                                                      /*dataId*/ 0, /*min*/ 7)
                         .Build();
    ASSERT_EQ(e.steps.size(), 1u);
    EXPECT_EQ(e.steps[0].kind, EventStepKind::MoveTo);
    EXPECT_EQ(e.steps[0].instanceDataId, 0);
    EXPECT_EQ(e.steps[0].instanceDataMin, 7u);
    EXPECT_EQ(e.steps[0].creatureEntry, 0u);  // instance gate, not a creature gate
}

// The builder's KillCreatureEngage marks the engage flag (vs plain KillCreature
// which only gates), and Timeout() tunes the last-added step's timeout.
TEST(DungeonEventBuilderTest, KillCreatureEngageAndTimeout)
{
    DungeonEvent e = EventBuilder(1, 1, "e")
                         .KillCreature(100)
                         .KillCreatureEngage(200)
                         .WaitForSpawn(300, true).Timeout(900000)
                         .Build();
    ASSERT_EQ(e.steps.size(), 3u);
    EXPECT_FALSE(e.steps[0].engage);
    EXPECT_TRUE(e.steps[1].engage);
    EXPECT_EQ(e.steps[1].creatureEntry, 200u);
    EXPECT_EQ(e.steps[2].timeoutMs, 900000u);
}

// UseItemAt carries the item, its use-spell, the RECEIPT gameobject and the
// anchor — and the GO means the opposite of what UseItemOnGO's does. There it is
// the TARGET of the cast; here it is the object the mechanic leaves BEHIND, which
// is what makes the step idempotent (the Culling of Stratholme's helper deletes
// the Suspicious Grain Crate and summons a Plagued one in its place, so there is
// no cast target to latch on afterwards).
TEST(DungeonEventBuilderTest, UseItemAtCarriesTheItemSpellReceiptAndAnchor)
{
    DungeonEvent e = EventBuilder(1, 1, "e")
                         .UseItemAt(/*itemId*/ 37888, /*spellId*/ 49590,
                                    /*receiptGoEntry*/ 190095,
                                    1579.42f, 621.45f, 99.73f)
                         .Timeout(120000)
                         .UseItemAt(37888, 49590, 190095, 1570.92f, 669.93f, 102.31f,
                                    /*radius*/ 6.0f)
                         .Build();
    ASSERT_EQ(e.steps.size(), 2u);

    EXPECT_EQ(e.steps[0].kind, EventStepKind::UseItemAt);
    EXPECT_EQ(e.steps[0].itemId, 37888u);
    EXPECT_EQ(e.steps[0].spellId, 49590u);
    EXPECT_EQ(e.steps[0].goEntry, 190095u);
    EXPECT_FLOAT_EQ(e.steps[0].x, 1579.42f);
    EXPECT_FLOAT_EQ(e.steps[0].y, 621.45f);
    EXPECT_FLOAT_EQ(e.steps[0].z, 99.73f);
    // radius 0 => the executor's own default arrival reach.
    EXPECT_FLOAT_EQ(e.steps[0].radius, 0.0f);
    EXPECT_EQ(e.steps[0].timeoutMs, 120000u);

    // An explicit radius overrides the default, and Timeout() tuned only the step
    // it followed.
    EXPECT_FLOAT_EQ(e.steps[1].radius, 6.0f);
    EXPECT_EQ(e.steps[1].timeoutMs, 0u);
}

// SkipIfTargetMissing / WaitTargetStill flag the last-added step's gossip bits.
TEST(DungeonEventBuilderTest, SkipIfTargetMissing)
{
    DungeonEvent e = EventBuilder(1, 1, "e")
                         .Gossip(100, 0)
                         .Gossip(200, 0).SkipIfTargetMissing().WaitTargetStill()
                         .Build();
    ASSERT_EQ(e.steps.size(), 2u);
    EXPECT_FALSE(e.steps[0].skipIfMissing);
    EXPECT_FALSE(e.steps[0].waitForStill);
    EXPECT_TRUE(e.steps[1].skipIfMissing);
    EXPECT_TRUE(e.steps[1].waitForStill);
}

// --- Milestone 2: conditional activation ----------------------------------

// Conditional() returns only EventActivation::Conditional events for the map.
// Sunken Temple (109) is anchored-only (forcefield ring anchors + statues etc.);
// Shadowfang Keep (33) has the conditional courtyard-door event; ZulFarrak (209)
// has exactly one conditional (the Zum'rah wake-up) alongside its two anchored.
TEST(DungeonEventConditional, ConditionalListFiltersByActivation)
{
    EXPECT_TRUE(DungeonEventRegistry::Conditional(109).empty());  // anchored only

    std::vector<DungeonEvent const*> zf = DungeonEventRegistry::Conditional(209);
    ASSERT_EQ(zf.size(), 1u);
    EXPECT_EQ(zf[0]->id, 3u);  // Wake Witch Doctor Zum'rah

    // SFK has the two faction-specific courtyard events (Alliance + Horde) plus
    // the Sorcerer's Gate voidwalker sweep.
    std::vector<DungeonEvent const*> sfk = DungeonEventRegistry::Conditional(33);
    ASSERT_EQ(sfk.size(), 3u);
    EXPECT_EQ(sfk[0]->id, 1u);
    EXPECT_TRUE(static_cast<bool>(sfk[0]->condition));  // Alliance
    EXPECT_EQ(sfk[1]->id, 2u);
    EXPECT_TRUE(static_cast<bool>(sfk[1]->condition));  // Horde
    EXPECT_EQ(sfk[2]->id, 3u);
    EXPECT_TRUE(static_cast<bool>(sfk[2]->condition));  // Arugal's Voidwalkers
    for (DungeonEvent const* e : sfk)
        EXPECT_EQ(e->activation, EventActivation::Conditional);
}

// Each SFK courtyard event: walk to the faction's cell lever, pull it (UseGO) to
// open the prison gate, gossip the freed prisoner (option 0), then wait for the
// Courtyard Door (18895) to open. Optional so a non-firing script degrades to the
// normal door-blocked stall instead of livelocking. Alliance frees Ashcrombe via
// lever 18901; Horde frees Adamant via lever 18900.
TEST(DungeonEventConditional, ShadowfangCourtyardEventShape)
{
    struct Faction { uint32 id; uint32 lever; uint32 prisoner; };
    for (Faction const& f : { Faction{1, 18901, 3850}, Faction{2, 18900, 3849} })
    {
        DungeonEvent const* e = DungeonEventRegistry::Find(33, f.id);
        ASSERT_NE(e, nullptr);
        EXPECT_EQ(e->activation, EventActivation::Conditional);
        EXPECT_FALSE(e->required);
        ASSERT_EQ(e->steps.size(), 5u);

        EXPECT_EQ(e->steps[0].kind, EventStepKind::MoveTo);  // to the lever

        EXPECT_EQ(e->steps[1].kind, EventStepKind::UseGameObject);
        EXPECT_EQ(e->steps[1].goEntry, f.lever);

        EXPECT_EQ(e->steps[2].kind, EventStepKind::Gossip);
        EXPECT_EQ(e->steps[2].creatureEntry, f.prisoner);
        EXPECT_EQ(e->steps[2].gossipOption, 0);

        EXPECT_EQ(e->steps[3].kind, EventStepKind::MoveTo);  // to the courtyard door

        EXPECT_EQ(e->steps[4].kind, EventStepKind::WaitForGameObjectState);
        EXPECT_EQ(e->steps[4].goEntry, 18895u);
        EXPECT_EQ(e->steps[4].wantState, 0u);  // GO_STATE_ACTIVE (open)
    }
}

// The Sorcerer's Gate (18972) is opened by 'Arugal's Voidwalker - On Just Died -
// Set GO State', not by the party. The gate wears an empty lock 85, so before
// this event the door-blocked action rated itself entitled and clicked it open
// inside the ~6s window between Fenrus dying and Arugal summoning the adds — the
// party walked out, the voidwalkers spawned behind it, and the run wedged.
//
// The shape that fixes it, and why each piece is load-bearing:
//   - an ARRIVAL step first, anchored on the summon ring, so the party is inside
//     the adds' 40yd Attack-Start radius when they appear (and so the event
//     can't false-latch "done" from across the map — the Stratholme #5 lint);
//   - a WaitForSpawn gate BEFORE the sweep, or the sweep certifies the empty
//     6s-window room clear and latches having killed nothing;
//   - the sweep entry-filtered to the voidwalkers, with a by-entry
//     KillCreatureEngage backstop for anything the position sweep can't see;
//   - Persistent, because the sweep is a real fight and a combat gap would
//     otherwise rewind a non-persistent event to step 0;
//   - Optional, so a wipe that burned the adds' 60s out-of-combat despawn
//     degrades to the door-blocked pause (which auto-resumes on open) instead
//     of a hard event stall.
TEST(DungeonEventConditional, ShadowfangSorcererGateVoidwalkerEventShape)
{
    DungeonEvent const* e = DungeonEventRegistry::Find(33, 3);
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(e->activation, EventActivation::Conditional);
    EXPECT_TRUE(static_cast<bool>(e->condition));
    EXPECT_TRUE(e->persistent);
    EXPECT_FALSE(e->required);

    ASSERT_EQ(e->steps.size(), 5u);

    // 1. Arrival on the summon ring — never straight to the gate.
    EXPECT_EQ(e->steps[0].kind, EventStepKind::MoveTo);

    // 2. Wait for the adds to exist before judging the room.
    EXPECT_EQ(e->steps[1].kind, EventStepKind::WaitForSpawn);
    EXPECT_EQ(e->steps[1].creatureEntry, 4627u);  // Arugal's Voidwalker

    // 3. Sweep the ring, voidwalkers only.
    EXPECT_EQ(e->steps[2].kind, EventStepKind::ClearRadius);
    ASSERT_EQ(e->steps[2].entryFilter.size(), 1u);
    EXPECT_EQ(e->steps[2].entryFilter[0], 4627u);
    // The clear verdict is only trusted from within DC_EVENT_CLEAR_JUDGE_RADIUS
    // (12) of the centre, so the arrival radius must land the tank inside it.
    EXPECT_LE(e->steps[0].radius, 12.0f);

    // 4. By-entry backstop for anything the position sweep couldn't resolve.
    EXPECT_EQ(e->steps[3].kind, EventStepKind::KillCreature);
    EXPECT_TRUE(e->steps[3].engage);
    EXPECT_EQ(e->steps[3].creatureEntry, 4627u);

    // 5. Confirm the gate the voidwalkers' death opens.
    EXPECT_EQ(e->steps[4].kind, EventStepKind::WaitForGameObjectState);
    EXPECT_EQ(e->steps[4].goEntry, 18972u);  // Sorcerer's Gate
    EXPECT_EQ(e->steps[4].wantState, 0u);    // GO_STATE_ACTIVE (open)
}

// Shadowfang Keep #34: a party that reaches the voidwalker ring after Arugal's
// Voidwalkers despawned. The registered event's real step list is folded
// through the real Advance: the spawn wait runs out, the Optional event ends
// Skipped, Drive's timeout test says it was a timeout, and the event's own
// hook decision opens the Sorcerer's Gate for the step that timed out. With
// the gate open, Optional latches the event and the clear goes on to Nandos,
// whose skip is no longer refused.
TEST(DungeonEventConditional, ShadowfangSorcererGateOpensWhenVoidwalkersMissed)
{
    namespace G = DcSfkSorcererGate;
    DungeonEvent const* e = DungeonEventRegistry::Find(G::MAP_ID, 3);
    ASSERT_NE(e, nullptr);
    ASSERT_TRUE(static_cast<bool>(e->onStepTimeout))
        << "the voidwalker event must carry the gate-opening step-timeout hook";

    DungeonEventProgress prog = Prog(3, 0, 0);
    uint32 now = 1000;
    // 1. The party reaches the spawn ring.
    ASSERT_EQ(DungeonEventExecutor::Advance(*e, prog, StepResult::Done, now, 30000),
              EventDriveOutcome::Running);
    ASSERT_EQ(prog.stepIndex, 1u);
    // 2. The adds are long gone: the spawn wait keeps Running until its timeout.
    uint32 const spawnTimeout = e->steps[1].timeoutMs;
    ASSERT_GT(spawnTimeout, 0u);
    EXPECT_EQ(DungeonEventExecutor::Advance(*e, prog, StepResult::Running,
                                            now + spawnTimeout - 1, 30000),
              EventDriveOutcome::Running);
    EventDriveOutcome const outcome = DungeonEventExecutor::Advance(
        *e, prog, StepResult::Running, now + spawnTimeout, 30000);
    EXPECT_EQ(outcome, EventDriveOutcome::Skipped);
    ASSERT_TRUE(DungeonEventExecutor::IsStepTimeout(StepResult::Running, outcome));

    // 3. The step Drive hands the hook is the one that timed out.
    ASSERT_LT(prog.stepIndex, e->steps.size());
    EventStep const& timedOut = e->steps[prog.stepIndex];
    EXPECT_EQ(timedOut.kind, EventStepKind::WaitForSpawn);
    EXPECT_TRUE(G::OpensOnTimeout(timedOut.kind, timedOut.creatureEntry, /*fenrusDead*/ true,
                                  /*gateShut*/ true, /*voidwalkerAlive*/ false));

    // 4. Gate open: Nandos is the next target and skipping him is not refused.
    EXPECT_FALSE(G::RefusesSkip(G::MAP_ID, G::NANDOS, /*gateShut*/ false));
}

// The gate opens ONLY for a missed summon, never for anything else.
TEST(DungeonEventConditional, ShadowfangSorcererGateStaysShutOtherwise)
{
    namespace G = DcSfkSorcererGate;
    DungeonEvent const* e = DungeonEventRegistry::Find(G::MAP_ID, 3);
    ASSERT_NE(e, nullptr);
    EventStep const& wait = e->steps[1];
    // Adds still alive: the party can still kill one and earn the gate.
    EXPECT_FALSE(G::OpensOnTimeout(wait.kind, wait.creatureEntry, true, true, true));
    // Fenrus alive: the summon has not even started.
    EXPECT_FALSE(G::OpensOnTimeout(wait.kind, wait.creatureEntry, false, true, false));
    // Gate already open: nothing to do.
    EXPECT_FALSE(G::OpensOnTimeout(wait.kind, wait.creatureEntry, true, false, false));
    // A later step (the sweep, the by-entry kill, the gate confirm) timing out
    // is not a missed summon.
    for (std::size_t i = 2; i < e->steps.size(); ++i)
        EXPECT_FALSE(G::OpensOnTimeout(e->steps[i].kind, e->steps[i].creatureEntry, true, true,
                                       false))
            << "step " << i;
    // A step that FAILED by itself (not Running into its timeout), and a
    // non-terminal outcome, are not timeouts, so Drive never runs the hook.
    EXPECT_FALSE(DungeonEventExecutor::IsStepTimeout(StepResult::Failed, EventDriveOutcome::Skipped));
    EXPECT_FALSE(DungeonEventExecutor::IsStepTimeout(StepResult::Blocked, EventDriveOutcome::Stalled));
    EXPECT_FALSE(DungeonEventExecutor::IsStepTimeout(StepResult::Running, EventDriveOutcome::Running));
    EXPECT_TRUE(DungeonEventExecutor::IsStepTimeout(StepResult::Running, EventDriveOutcome::Stalled));
    EXPECT_TRUE(DungeonEventExecutor::IsStepTimeout(StepResult::Running, EventDriveOutcome::Aborted));
}

// Drive runs the hook only on a real timeout, and only with the step that ran.
TEST(DungeonEventConditional, DriveRunsStepTimeoutHookOnlyOnTimeout)
{
    std::string const src = DcSourceScan::StripComments(DcSourceScan::ReadFile(
        DcSourceScan::ModuleSrc() / "Ai/Dungeon/DungeonClear/Util/DungeonEventExecutor.cpp"));
    auto const at = src.find("ev.onStepTimeout(bot, context, active)");
    ASSERT_NE(at, std::string::npos) << "Drive must call the event's step-timeout hook";
    auto const lineStart = src.rfind("if (", at);
    ASSERT_NE(lineStart, std::string::npos);
    EXPECT_NE(src.substr(lineStart, at - lineStart).find("IsStepTimeout(result, outcome)"),
              std::string::npos)
        << "the hook must be gated on a real step timeout";
}

// Sorcerer's Gate shut: `dc skip` of either boss behind it is refused with one
// reason naming GO 18972, before the skip list or the enabled flag change, so
// the run is not switched off while Nandos and Arugal remain.
TEST(DungeonEventConditional, DcSkipRefusedWhileSorcererGateShut)
{
    namespace G = DcSfkSorcererGate;
    EXPECT_TRUE(G::RefusesSkip(G::MAP_ID, G::NANDOS, /*gateShut*/ true));
    EXPECT_TRUE(G::RefusesSkip(G::MAP_ID, G::ARUGAL, /*gateShut*/ true));
    // Bosses in front of the gate, other maps, and an open gate are not judged.
    EXPECT_FALSE(G::RefusesSkip(G::MAP_ID, G::FENRUS, true));
    EXPECT_FALSE(G::RefusesSkip(36, G::NANDOS, true));
    EXPECT_FALSE(G::RefusesSkip(G::MAP_ID, G::ARUGAL, false));
    EXPECT_NE(std::string(G::SKIP_REFUSED_REASON).find("GO 18972"), std::string::npos);
    EXPECT_NE(std::string(G::OPENED_ON_TIMEOUT_LOG).find("GO 18972"), std::string::npos);

    // DcSkipAction consults the decision before it records the skip or can
    // clear the enabled flag.
    std::string const src = DcSourceScan::StripComments(DcSourceScan::ReadFile(
        DcSourceScan::ModuleSrc() / "Ai/Dungeon/DungeonClear/Action/DungeonClearChatActions.cpp"));
    auto const body = src.find("bool DcSkipAction::Execute(");
    ASSERT_NE(body, std::string::npos);
    auto const refuse = src.find("RefuseSkipBehindShutSorcererGate(botAI, bot, current->entry)", body);
    auto const record = src.find("skipped.insert(current->entry)", body);
    auto const disable = src.find("enabled = false", body);
    ASSERT_NE(refuse, std::string::npos) << "dc skip must consult the Sorcerer's Gate refusal";
    ASSERT_NE(record, std::string::npos);
    ASSERT_NE(disable, std::string::npos);
    EXPECT_LT(refuse, record);
    EXPECT_LT(refuse, disable);
    auto const helper = src.find("bool RefuseSkipBehindShutSorcererGate(");
    ASSERT_NE(helper, std::string::npos);
    auto const helperEnd = src.find("return true;", helper);
    std::string const helperBody = src.substr(helper, helperEnd - helper);
    EXPECT_NE(helperBody.find("DcSfkSorcererGate::RefusesSkip("), std::string::npos);
    EXPECT_NE(helperBody.find("LOG_INFO("), std::string::npos);
}

// The synthetic latch key is pure, injective, and lives in a high range that
// can't collide with real creature/anchor entries.
TEST(DungeonEventConditional, ConditionalLatchKeyIsHighAndInjective)
{
    EXPECT_EQ(DungeonEventExecutor::ConditionalLatchKey(1),
              DungeonEventExecutor::ConditionalLatchKey(1));
    EXPECT_NE(DungeonEventExecutor::ConditionalLatchKey(1),
              DungeonEventExecutor::ConditionalLatchKey(2));
    EXPECT_GT(DungeonEventExecutor::ConditionalLatchKey(1), 1000000u);
}

// Repeatable conditional events never latch (they stay re-runnable after a wipe),
// so DcBossesAction must report them "dead" once the first real boss sorting
// after them is dead rather than leaving them "alive" for the rest of the run.
TEST(DungeonEventConditional, RepeatableEventsReportDeadOnceNextBossIsDead)
{
    using DcPanelEventDecision::PanelAnchor;
    using DcPanelEventDecision::ResolveRepeatableEventStatus;

    std::vector<PanelAnchor> const anchors = {
        {12557u, 0u, true},   // Grethok (boss before the event)
        {90001u, 1u, false},  // non-boss Travel/Objective anchor right after the event
        {12435u, 2u, true},   // Razorgore (first real boss sorting after 0.5)
        {13020u, 3u, true},   // Vaelastrasz (later boss)
    };

    // Repeatable event + dead next boss -> "dead" (ignoring non-boss anchor at 1).
    EXPECT_EQ(ResolveRepeatableEventStatus(/*repeatable*/ true, "alive", 0.5, anchors, {12435u}),
              "dead");

    // Repeatable event + alive next boss (even if prior or later bosses are dead) -> "alive".
    EXPECT_EQ(ResolveRepeatableEventStatus(/*repeatable*/ true, "alive", 0.5, anchors,
                                           {12557u, 13020u}),
              "alive");

    // Non-boss anchor entries are ignored even if their entry is in deadBossEntries.
    EXPECT_EQ(ResolveRepeatableEventStatus(/*repeatable*/ true, "alive", 0.5, anchors, {90001u}),
              "alive");

    // Off-path repeatable event (order key 99.0, no boss sorting after it) -> "alive".
    EXPECT_EQ(ResolveRepeatableEventStatus(/*repeatable*/ true, "alive", 99.0, anchors,
                                           {12557u, 12435u, 13020u}),
              "alive");

    // Non-repeatable event + dead next boss -> stays "alive" (must rely on its own latch).
    EXPECT_EQ(ResolveRepeatableEventStatus(/*repeatable*/ false, "alive", 0.5, anchors, {12435u}),
              "alive");

    // Already-skipped repeatable event keeps its "skipped" status.
    EXPECT_EQ(ResolveRepeatableEventStatus(/*repeatable*/ true, "skipped", 0.5, anchors, {12435u}),
              "skipped");
}

// DcStatusPublisher::BuildStatusPayload must surface running conditional events
// (guarded by ConditionalEventProgress), route planning, and swimming instead of
// falling through to Idle.
TEST(DungeonEventConditional, StatusPublisherReportsScriptedEventSwimAndPlanningRoute)
{
    using DcStatusPhaseDecision::Classify;
    using DcStatusPhaseDecision::Inputs;
    using DcStatusPhaseDecision::Status;

    // Active conditional event -> ("event", "Running event: ...").
    {
        Inputs in;
        in.phase = "event";
        in.runningEventName = "Destroy the eggs";
        in.hasNextBoss = true;
        in.bossName = "Razorgore the Untamed";
        in.routeReady = true;
        Status const st = Classify(in);
        EXPECT_EQ(st.state, "event");
        EXPECT_EQ(st.detail, "Running event: Destroy the eggs.");
    }

    // Stale phase == "event" with no running event does not emit "event".
    {
        Inputs in;
        in.phase = "event";
        in.runningEventName = "";
        in.hasNextBoss = true;
        in.bossName = "Razorgore the Untamed";
        in.routeReady = true;
        in.isMoving = false;
        Status const st = Classify(in);
        EXPECT_NE(st.state, "event");
        EXPECT_EQ(st.state, "idle");
        EXPECT_EQ(st.detail, "Holding near Razorgore the Untamed.");
    }

    // phase == "planning route" with routeReady == true -> ("pathing", ...).
    {
        Inputs in;
        in.phase = "planning route";
        in.hasNextBoss = true;
        in.bossName = "Vaelastrasz the Corrupt";
        in.routeReady = true;
        Status const st = Classify(in);
        EXPECT_EQ(st.state, "pathing");
        EXPECT_EQ(st.detail, "Plotting a route to Vaelastrasz the Corrupt.");
    }

    // phase == "swimming" with next boss -> ("moving", "Swimming toward ...").
    {
        Inputs in;
        in.phase = "swimming";
        in.hasNextBoss = true;
        in.bossName = "Lady Sarevess";
        in.routeReady = true;
        Status const st = Classify(in);
        EXPECT_EQ(st.state, "moving");
        EXPECT_EQ(st.detail, "Swimming toward Lady Sarevess.");
    }

    // phase == "swimming" without next boss -> ("moving", "Swimming.").
    {
        Inputs in;
        in.phase = "swimming";
        in.hasNextBoss = false;
        Status const st = Classify(in);
        EXPECT_EQ(st.state, "moving");
        EXPECT_EQ(st.detail, "Swimming.");
    }

    // Baseline phases remain intact: recovering, pursuing, moving.
    {
        Inputs in;
        in.phase = "recovering";
        in.hasNextBoss = true;
        in.bossName = "Broodlord Lashlayer";
        in.routeReady = true;
        Status const st = Classify(in);
        EXPECT_EQ(st.state, "recovering");
        EXPECT_EQ(st.detail, "Stuck; replanning the route to Broodlord Lashlayer.");
    }
    {
        Inputs in;
        in.phase = "pursuing";
        in.hasNextBoss = true;
        in.bossName = "Broodlord Lashlayer";
        in.routeReady = true;
        Status const st = Classify(in);
        EXPECT_EQ(st.state, "pursuing");
        EXPECT_EQ(st.detail, "Closing in on Broodlord Lashlayer.");
    }
    {
        Inputs in;
        in.phase = "moving";
        in.hasNextBoss = true;
        in.bossName = "Broodlord Lashlayer";
        in.routeReady = true;
        Status const st = Classify(in);
        EXPECT_EQ(st.state, "moving");
        EXPECT_EQ(st.detail, "En route to Broodlord Lashlayer.");
    }
}

// Progress freshness guards DcStatusPublisher against naming a finished or
// lapsed conditional event whose eventId stayed set in ConditionalEventProgress.
TEST(DungeonEventConditional, StatusPublisherIgnoresStaleOrFinishedEventProgress)
{
    using DcStatusPhaseDecision::Classify;
    using DcStatusPhaseDecision::Inputs;
    using DcStatusPhaseDecision::IsEventProgressFresh;
    using DcStatusPhaseDecision::Status;

    constexpr uint32_t kStaleGapMs = 20000u;

    // Active step within the stale gap is fresh (including exact boundary).
    EXPECT_TRUE(IsEventProgressFresh(/*eventId*/ 1u, /*elapsed*/ 0u, kStaleGapMs,
                                     /*stepIndex*/ 0u, /*stepCount*/ 2u));
    EXPECT_TRUE(IsEventProgressFresh(/*eventId*/ 1u, /*elapsed*/ kStaleGapMs, kStaleGapMs,
                                     /*stepIndex*/ 1u, /*stepCount*/ 2u));

    // Zero eventId, elapsed past stale gap, or finished stepIndex (>= stepCount)
    // must all report not fresh.
    EXPECT_FALSE(IsEventProgressFresh(/*eventId*/ 0u, /*elapsed*/ 0u, kStaleGapMs,
                                      /*stepIndex*/ 0u, /*stepCount*/ 2u));
    EXPECT_FALSE(IsEventProgressFresh(/*eventId*/ 1u, /*elapsed*/ kStaleGapMs + 1u, kStaleGapMs,
                                      /*stepIndex*/ 0u, /*stepCount*/ 2u));
    EXPECT_FALSE(IsEventProgressFresh(/*eventId*/ 1u, /*elapsed*/ 100u, kStaleGapMs,
                                      /*stepIndex*/ 2u, /*stepCount*/ 2u));
    EXPECT_FALSE(IsEventProgressFresh(/*eventId*/ 1u, /*elapsed*/ 100u, kStaleGapMs,
                                      /*stepIndex*/ 0u, /*stepCount*/ 0u));

    // When freshness is false, DcStatusPublisher leaves runningEventName empty
    // so a stale phase == "event" falls through instead of claiming the old event.
    Inputs in;
    in.phase = "event";
    in.runningEventName =
        IsEventProgressFresh(/*eventId*/ 1u, /*elapsed*/ kStaleGapMs + 1u, kStaleGapMs,
                             /*stepIndex*/ 0u, /*stepCount*/ 1u)
            ? "Ring the Gong of Bethekk"
            : "";
    in.hasNextBoss = true;
    in.bossName = "High Priestess Arlokk";
    in.routeReady = true;
    in.isMoving = true;
    Status const st = Classify(in);
    EXPECT_EQ(st.state, "moving");
    EXPECT_EQ(st.detail, "En route to High Priestess Arlokk.");
}

// Raid muster and wipe chat lines must contain a valid UTF-8 em dash (U+2014,
// E2 80 94), never the double-encoded mojibake sequence (C3 A2 C2 80 C2 94).
TEST(DungeonEventConditional, ChatMessagesHaveNoDoubleEncodedEmDashMojibake)
{
    static char const kMojibake[] = "\xC3\xA2\xC2\x80\xC2\x94";
    static char const kUtf8EmDash[] = "\xE2\x80\x94";

    std::string const muster = DcSourceScan::ReadFile(
        DcSourceScan::ModuleSrc() / "Ai/Dungeon/DungeonClear/Util/DcRaidMuster.cpp");
    ASSERT_FALSE(muster.empty());
    EXPECT_EQ(muster.find(kMojibake), std::string::npos)
        << "DcRaidMuster.cpp contains double-encoded UTF-8 em-dash mojibake";
    EXPECT_NE(muster.find(std::string(" ") + kUtf8EmDash + " topping off before the pull."),
              std::string::npos);

    std::string const rez = DcSourceScan::ReadFile(
        DcSourceScan::ModuleSrc() / "Ai/Dungeon/DungeonClear/Util/DcRezRecovery.cpp");
    ASSERT_FALSE(rez.empty());
    EXPECT_EQ(rez.find(kMojibake), std::string::npos)
        << "DcRezRecovery.cpp contains double-encoded UTF-8 em-dash mojibake";
    EXPECT_NE(rez.find(std::string("The raid wiped ") + kUtf8EmDash + " regrouping at the entrance "),
              std::string::npos);
}

// --- Milestone 3: room-aggro pre-clear -----------------------------------

// The SM Cathedral (189) room-aggro pre-clear is a Conditional gate (condition 3)
// with a single KillCreature step in "room-trash mode" (creatureEntry 0). It is
// required (hold the boss pull until the room is clear).
TEST(DungeonEventRoomAggro, ScarletCathedralEventShape)
{
    DungeonEvent const* e = DungeonEventRegistry::Find(189, 1);
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(e->activation, EventActivation::Conditional);
    EXPECT_TRUE(static_cast<bool>(e->condition));
    EXPECT_TRUE(e->required);
    ASSERT_EQ(e->steps.size(), 1u);
    EXPECT_EQ(e->steps[0].kind, EventStepKind::KillCreature);
    EXPECT_EQ(e->steps[0].creatureEntry, 0u);  // room-trash mode
}

// Scholomance (289) re-uses the same room-aggro pre-clear shape for the merged
// Marduk & Vectus boss: Conditional(3) + a lone KillCreature(0) room-trash step.
TEST(DungeonEventRoomAggro, ScholomanceMardukVectusEventShape)
{
    DungeonEvent const* e = DungeonEventRegistry::Find(289, 1);
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(e->activation, EventActivation::Conditional);
    EXPECT_TRUE(static_cast<bool>(e->condition));
    EXPECT_TRUE(e->required);
    ASSERT_EQ(e->steps.size(), 1u);
    EXPECT_EQ(e->steps[0].kind, EventStepKind::KillCreature);
    EXPECT_EQ(e->steps[0].creatureEntry, 0u);  // room-trash mode

    EXPECT_TRUE(DungeonEventRegistry::IsRoomAggroPreClear(*e));
    EXPECT_TRUE(DungeonEventRegistry::HasRoomAggroEvent(289));
}

// IsRoomAggroPreClear distinguishes the room-trash gate from the step-driven
// SFK gossip events and from anchored objectives — only the lone-KillCreature(0)
// Conditional shape qualifies, so HasRoomAggroEvent flags only those maps.
TEST(DungeonEventRoomAggro, PredicateAndHasRoomAggroEvent)
{
    DungeonEvent const* cath = DungeonEventRegistry::Find(189, 1);
    DungeonEvent const* sfk = DungeonEventRegistry::Find(33, 1);   // gossip event
    DungeonEvent const* st = DungeonEventRegistry::Find(109, 1);   // forcefield anchor
    ASSERT_NE(cath, nullptr);
    ASSERT_NE(sfk, nullptr);
    ASSERT_NE(st, nullptr);

    EXPECT_TRUE(DungeonEventRegistry::IsRoomAggroPreClear(*cath));
    EXPECT_FALSE(DungeonEventRegistry::IsRoomAggroPreClear(*sfk));
    // ST's forcefield is an Anchored ring-anchor event, not the lone
    // Conditional KillCreature(0) room-trash shape.
    EXPECT_FALSE(DungeonEventRegistry::IsRoomAggroPreClear(*st));

    EXPECT_TRUE(DungeonEventRegistry::HasRoomAggroEvent(189));
    EXPECT_FALSE(DungeonEventRegistry::HasRoomAggroEvent(33));   // gossip only
    EXPECT_FALSE(DungeonEventRegistry::HasRoomAggroEvent(109));  // anchored only
    EXPECT_FALSE(DungeonEventRegistry::HasRoomAggroEvent(0));

    // A non-Conditional KillCreature(0) (e.g. a hypothetical anchored row) is NOT
    // a room-aggro pre-clear — the activation guard matters.
    DungeonEvent anchored = EventBuilder(1, 1, "x").Anchored(0).KillCreature(0).Build();
    EXPECT_FALSE(DungeonEventRegistry::IsRoomAggroPreClear(anchored));
}

// --- Scripted targets (DcScriptedTarget) ----------------------------------

// One scripted-target row expands into one travel objective and one anchored
// event per stop: every stop gossips the NPC, and the last stop also kills it.
// Ids, encounter slots and order keys count up from the row's firsts.
TEST(DungeonEventAnchored, ScriptedTargetExpandsIntoGossipStopsThenAKill)
{
    DcScriptedTarget t;
    t.mapId = 1;
    t.creatureEntry = 777;
    t.name = "Runner";
    t.gossipOption = 0;
    t.stops = { {1.0f, 2.0f, 3.0f}, {10.0f, 20.0f, 30.0f}, {100.0f, 200.0f, 300.0f} };
    t.firstEventId = 40;
    t.firstObjectiveSeq = 7;
    t.firstEncounterIndex = 60;
    t.firstOrder = 3;

    std::vector<DungeonEvent> const events = DcScripted::Events(t);
    ASSERT_EQ(events.size(), 3u);
    for (size_t i = 0; i < events.size(); ++i)
    {
        DungeonEvent const& e = events[i];
        EXPECT_EQ(e.mapId, 1u);
        EXPECT_EQ(e.id, 40u + i);
        EXPECT_EQ(e.activation, EventActivation::Anchored);
        EXPECT_TRUE(e.persistent);
        EXPECT_FALSE(e.required);  // Optional
        ASSERT_FALSE(e.steps.empty());
        EXPECT_EQ(e.steps[0].kind, EventStepKind::Gossip);
        EXPECT_EQ(e.steps[0].creatureEntry, 777u);
        EXPECT_EQ(e.steps[0].gossipOption, 0);
        EXPECT_TRUE(e.steps[0].skipIfMissing) << "a dead target must not hold the run";
        EXPECT_GE(e.steps[0].timeoutMs, 60000u) << "covers the NPC's run to the stop";
        bool const last = i + 1 == events.size();
        ASSERT_EQ(e.steps.size(), last ? 2u : 1u);
        if (last)
        {
            EXPECT_EQ(e.steps[1].kind, EventStepKind::KillCreature);
            EXPECT_TRUE(e.steps[1].engage);
            EXPECT_EQ(e.steps[1].creatureEntry, 777u);
        }
    }
    EXPECT_EQ(events[0].name, "Runner: gossip 1 of 3");
    EXPECT_EQ(events[2].name, "Runner: gossip 3 of 3, then kill");

    std::vector<DungeonBossInfo> const objectives = DcScripted::Objectives(t);
    std::vector<uint32> const wing = DcScripted::WingEntries(t);
    ASSERT_EQ(objectives.size(), 3u);
    ASSERT_EQ(wing.size(), 3u);
    for (size_t i = 0; i < objectives.size(); ++i)
    {
        DungeonBossInfo const& o = objectives[i];
        uint32 const n = static_cast<uint32>(i);
        EXPECT_EQ(o.kind, DungeonAnchorKind::Objective);
        EXPECT_EQ(o.entry, BossRosterRegistry::ObjectiveEntry(7 + n));
        EXPECT_EQ(wing[i], o.entry);
        EXPECT_EQ(o.eventId, 40u + n);
        EXPECT_EQ(o.encounterIndex, 60u + n);
        EXPECT_EQ(o.orderOverride, 3 + static_cast<int32>(n));
        EXPECT_EQ(o.mapId, 1u);
        EXPECT_FLOAT_EQ(o.x, t.stops[i].x);
        EXPECT_FLOAT_EQ(o.y, t.stops[i].y);
        EXPECT_FLOAT_EQ(o.z, t.stops[i].z);
        EXPECT_EQ(o.name, events[i].name);
    }
}

// Dire Maul East: Pusillin (14354) carries the Crescent Key. His row is five
// gossips (his spawn plus the end of each of his four waypoint paths), wired as
// map-429 events 18-22, and the fifth also kills him once he turns hostile.
TEST(DungeonEventAnchored, DireMaulPusillinIsFiveGossipsThenAKill)
{
    DcScriptedTarget const& row = DireMaulPusillin();
    EXPECT_EQ(row.mapId, 429u);
    EXPECT_EQ(row.creatureEntry, 14354u);
    ASSERT_EQ(row.stops.size(), 5u);
    EXPECT_NEAR(row.stops.front().x, 86.19f, 0.01f);   // spawn
    EXPECT_NEAR(row.stops.back().y, -701.42f, 0.01f);  // where he fights

    for (uint32 id = 18; id <= 22; ++id)
    {
        DungeonEvent const* e = DungeonEventRegistry::Find(429, id);
        ASSERT_NE(e, nullptr) << "missing Pusillin event " << id;
        EXPECT_EQ(e->activation, EventActivation::Anchored);
        EXPECT_TRUE(e->persistent);
        ASSERT_FALSE(e->steps.empty());
        EXPECT_EQ(e->steps[0].kind, EventStepKind::Gossip);
        EXPECT_EQ(e->steps[0].creatureEntry, 14354u);
        EXPECT_EQ(e->steps[0].gossipOption, 0);
    }
    DungeonEvent const* last = DungeonEventRegistry::Find(429, 22);
    ASSERT_NE(last, nullptr);
    ASSERT_EQ(last->steps.size(), 2u);
    EXPECT_EQ(last->steps[1].kind, EventStepKind::KillCreature);
    EXPECT_TRUE(last->steps[1].engage);
    EXPECT_EQ(last->steps[1].creatureEntry, 14354u);
    EXPECT_EQ(DungeonEventRegistry::Find(429, 23), nullptr);
}

// --- Dire Maul West (map 429) --------------------------------------------

// Immol'thar's five Crystal Generator pylons (events 4-8) are Anchored UseGO +
// Wait objectives — Persistent (a combat gap at a guarded pylon must not rewind
// and re-click the spent BUTTON) and Optional (a misfire degrades to standing at
// the still-shielded boss). Each clicks one generator GO; the instance flips the
// pylon bit and, at all five, makes Immol'thar attackable.
TEST(DungeonEventAnchored, DireMaulWestPylonEventShape)
{
    struct Pylon { uint32 eventId; uint32 goEntry; };
    for (Pylon const& p : { Pylon{4, 177259}, Pylon{5, 177257}, Pylon{6, 177258},
                            Pylon{7, 179504}, Pylon{8, 179505} })
    {
        DungeonEvent const* e = DungeonEventRegistry::Find(429, p.eventId);
        ASSERT_NE(e, nullptr) << "missing pylon event " << p.eventId;
        EXPECT_EQ(e->activation, EventActivation::Anchored);
        EXPECT_TRUE(e->persistent);
        EXPECT_FALSE(e->required);  // Optional
        // Uldaman keeper pattern: clear the guards, close to the crystal, click,
        // wait. ClearRadius first (kill guards/treants), then MoveTo (reach the
        // dais), then UseGO (click), then Wait (activation delay).
        ASSERT_EQ(e->steps.size(), 4u);
        EXPECT_EQ(e->steps[0].kind, EventStepKind::ClearRadius);
        EXPECT_GT(e->steps[0].radius, 15.0f);      // covers guards + blink hop
        EXPECT_GT(e->steps[0].timeoutMs, 30000u);  // generous for a caster pack
        EXPECT_EQ(e->steps[1].kind, EventStepKind::MoveTo);
        EXPECT_EQ(e->steps[2].kind, EventStepKind::UseGameObject);
        EXPECT_EQ(e->steps[2].goEntry, p.goEntry);
        EXPECT_EQ(e->steps[3].kind, EventStepKind::Wait);
        EXPECT_GT(e->steps[3].durationMs, 0u);
    }
}

// The Warpwood entrance is swept by two small ClearRadius-only Anchored
// waypoints (events 429/11 west, 429/12 east), ordered first. Small radius (so
// the tank fights the closing pack in place, not chasing far); no UseGO.
TEST(DungeonEventAnchored, DireMaulWestEntranceSweepShape)
{
    for (uint32 id : {11u, 12u})
    {
        DungeonEvent const* e = DungeonEventRegistry::Find(429, id);
        ASSERT_NE(e, nullptr) << "missing entrance sweep event " << id;
        EXPECT_EQ(e->activation, EventActivation::Anchored);
        EXPECT_TRUE(e->persistent);
        EXPECT_FALSE(e->required);  // Optional
        ASSERT_EQ(e->steps.size(), 1u);
        EXPECT_EQ(e->steps[0].kind, EventStepKind::ClearRadius);
        EXPECT_GT(e->steps[0].radius, 30.0f);
        EXPECT_LT(e->steps[0].radius, 60.0f);      // small -> fight in place
        EXPECT_GT(e->steps[0].timeoutMs, 30000u);
    }
}

// The two Crescent Key doors (events 9/10, conditions 14/15) are on-path
// Conditional door events — the same UseGO + WaitForGameObjectState shape as the
// Gordok doors, so they preempt the door-blocked stall. GameObject::Use on a DOOR
// ignores the lock, so no Crescent Key is needed.
TEST(DungeonEventConditional, DireMaulWestCrescentDoorEventShape)
{
    struct Door { uint32 eventId; uint32 goEntry; };
    for (Door const& d : { Door{9, 177221}, Door{10, 179550} })
    {
        DungeonEvent const* e = DungeonEventRegistry::Find(429, d.eventId);
        ASSERT_NE(e, nullptr) << "missing crescent door event " << d.eventId;
        EXPECT_EQ(e->activation, EventActivation::Conditional);
        EXPECT_TRUE(static_cast<bool>(e->condition));
        EXPECT_FALSE(e->required);  // Optional
        ASSERT_EQ(e->steps.size(), 2u);
        EXPECT_EQ(e->steps[0].kind, EventStepKind::UseGameObject);
        EXPECT_EQ(e->steps[0].goEntry, d.goEntry);
        EXPECT_EQ(e->steps[1].kind, EventStepKind::WaitForGameObjectState);
        EXPECT_EQ(e->steps[1].goEntry, d.goEntry);
        EXPECT_EQ(e->steps[1].wantState, 0u);  // GO_STATE_ACTIVE (open)

    }
}

// Wailing Caverns FINALE: the Disciple of Naralex escort (event 2). Anchored +
// Persistent (it spans 3 ambushes + the final-chamber waves + Mutanus — every
// combat is a >1s gap that would rewind a non-persistent event). Step 0 is a
// short MoveTo so the persistent stepIndex reaches 1 (the at-objective sticky);
// step 1 is the escort proper, completing STRICTLY on Mutanus (3654, bit 7) —
// never on "reached the end".
TEST(DungeonEventRegistryTest, WailingCavernsDiscipleEscort)
{
    DungeonEvent const* e = DungeonEventRegistry::Find(43, 2);
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(e->activation, EventActivation::Anchored);
    EXPECT_TRUE(e->persistent);
    EXPECT_TRUE(e->required);
    ASSERT_EQ(e->steps.size(), 2u);

    EXPECT_EQ(e->steps[0].kind, EventStepKind::MoveTo);  // close to the Disciple

    EventStep const& esc = e->steps[1];
    EXPECT_EQ(esc.kind, EventStepKind::EscortCreature);
    EXPECT_EQ(esc.creatureEntry, 3678u);   // Disciple of Naralex
    EXPECT_EQ(esc.gossipOption, 0);        // "Let the event begin!"
    EXPECT_EQ(esc.escortDoneEntry, 3654u); // Mutanus the Devourer
    EXPECT_EQ(esc.escortDoneBit, 7);       // his DungeonEncounter bit
}

// ZulFarrak Zum'rah wake-up (map 209, id 3). He spawns FRIENDLY (faction 35) and
// only turns hostile when someone crosses area trigger 962 — a client packet no
// bot sends for a non-teleport trigger, so an all-bot party deadlocks on a live
// but unattackable boss. CONDITIONAL (his state, not a travel anchor, decides) +
// REPEATABLE (a wipe restores faction 35, and a one-shot latch would leave the
// retry deadlocked). A single Custom step (hook 5) sets the faction the trigger's
// SmartAI row would have set; forging the packet was tried first and did not work
// live, so no MoveTo-onto-the-trigger step remains.
TEST(DungeonEventConditional, ZulFarrakZumrahWakeEventShape)
{
    DungeonEvent const* e = DungeonEventRegistry::Find(209, 3);
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(e->activation, EventActivation::Conditional);
    EXPECT_TRUE(static_cast<bool>(e->condition));
    EXPECT_TRUE(e->repeatable);
    EXPECT_EQ(e->panelGatesBossEntry, 7271u);  // folds under Zum'rah in the panel

    ASSERT_EQ(e->steps.size(), 1u);
    EXPECT_EQ(e->steps[0].kind, EventStepKind::Custom);
    EXPECT_EQ(e->steps[0].hookId, 5u);
    EXPECT_TRUE(ObjectiveHookRegistry::Has(e->steps[0].hookId));
}

// --- DungeonEventProgress::BeginEvent -------------------------------------

// THE REGRESSION GATE FOR tr-20260910-073715-4, where the Culling of Stratholme
// Town Hall leg stalled on its FIRST tick instead of after the escort watchdog's
// 15-second dead-air window.
//
// Drive re-bases the per-activation clocks whenever the event id changes, but the
// two escort clocks used not to be among them. They are only ever stamped by
// escort PROGRESS, never by entering an escort, so a run whose second escort leg
// began eleven minutes after its first inherited an eleven-minute-old
// escortProgressMs — already far past DC_ESCORT_DEAD_AIR_MS before the new leg had
// looked at anything. The leg is entitled to its full grace; that is the whole
// point of a dead-air window rather than a flat timeout.
TEST(DungeonEventProgressTest, BeginEventRebasesTheEscortClocks)
{
    DungeonEventProgress p = Prog(/*eventId*/ 1, /*stepIndex*/ 3, /*stepStartMs*/ 1000);
    // Leg one ran long and left both escort clocks stamped.
    p.escortProgressMs = 1234;
    p.escortCombatWedgeMs = 5678;

    p.BeginEvent(/*newEventId*/ 2, /*now*/ 700000);

    EXPECT_EQ(p.escortProgressMs, 0u)
        << "the new event inherited the previous escort leg's dead-air clock — its"
           " first tick that cannot see the escortee will stall immediately instead"
           " of after the 15s window";
    EXPECT_EQ(p.escortCombatWedgeMs, 0u)
        << "the new event inherited the previous escort leg's combat-wedge clock,"
           " so a fresh escortee could be force-evaded on its first in-combat tick";

    // And it still does everything it did before.
    EXPECT_EQ(p.eventId, 2u);
    EXPECT_EQ(p.stepIndex, 0u);
    EXPECT_EQ(p.attempts, 0u);
    EXPECT_EQ(p.maxStepIndex, 0u);
    EXPECT_EQ(p.stepStartMs, 700000u);
    EXPECT_EQ(p.progressMs, 700000u);
}

// The clocks that OUTLIVE an event must survive it: instanceId is what detects a
// re-entered instance (a Reset, not a BeginEvent), and lastDriveMs is the gap
// detector that decides whether this activation is a continuation or a lapse.
// Zeroing either here would turn every event change into a false fresh-instance
// or false-lapse signal.
TEST(DungeonEventProgressTest, BeginEventLeavesCrossEventStateAlone)
{
    DungeonEventProgress p = Prog(1);
    p.instanceId = 42;
    p.lastDriveMs = 9999;
    p.relocationCombatHoldMs = 4321;

    p.BeginEvent(2, 700000);

    EXPECT_EQ(p.instanceId, 42u);
    EXPECT_EQ(p.lastDriveMs, 9999u);
    EXPECT_EQ(p.relocationCombatHoldMs, 4321u);
}

// --- any-of spawn gate (OrSpawnOf) ------------------------------------------
// A spawn whose entry the script rolls per instance (Karazhan's Opera cast) is
// waited on by listing every entry it may be; the gate clears on any of them.

TEST(EventBuilderAnyOfTest, OrSpawnOfWidensTheGarrisonGate)
{
    DungeonEvent const ev = EventBuilder(1, 1, "any-of")
                                .MoveToHoldUntilSpawn(1.0f, 2.0f, 3.0f, 5.0f, 100)
                                .OrSpawnOf({200, 300})
                                .Build();
    ASSERT_EQ(ev.steps.size(), 1u);
    std::vector<uint32> const gate = EventStepGateEntries(ev.steps[0]);
    ASSERT_EQ(gate.size(), 3u);
    for (uint32 entry : {100u, 200u, 300u})
        EXPECT_NE(std::find(gate.begin(), gate.end(), entry), gate.end()) << entry;
}

TEST(EventBuilderAnyOfTest, OrSpawnOfAppliesToWaitForSpawnToo)
{
    DungeonEvent const ev = EventBuilder(1, 1, "any-of")
                                .WaitForSpawn(100)
                                .OrSpawnOf({200})
                                .Build();
    EXPECT_EQ(EventStepGateEntries(ev.steps[0]), (std::vector<uint32>{100, 200}));
}

TEST(EventBuilderAnyOfTest, PlainGateIsTheSingleEntry)
{
    DungeonEvent const ev = EventBuilder(1, 1, "plain").WaitForSpawn(100).Build();
    EXPECT_EQ(EventStepGateEntries(ev.steps[0]), (std::vector<uint32>{100}));
    // A gate listing only alternatives (creatureEntry 0) still has entries.
    EventStep s;
    s.orEntries = {0, 7};
    EXPECT_EQ(EventStepGateEntries(s), (std::vector<uint32>{7}));
}

// --- boss-state garrison gate ---------------------------------------------
// A boss state is not monotonic (an evade puts it back to NOT_STARTED, a wipe to
// FAIL), so the gate takes a set of states to clear on and a set that rewinds the
// event. EncounterState values: NOT_STARTED 0, IN_PROGRESS 1, FAIL 2, DONE 3.

TEST(EventBuilderBossStateTest, GarrisonCarriesSlotAndMasks)
{
    DungeonEvent const ev = EventBuilder(1, 1, "boss state")
                                .MoveToHoldUntilBossState(1.0f, 2.0f, 3.0f, 8.0f, 4,
                                                          DcBossStateBit(3))
                                .RestartOnBossState(DcBossStateBit(2))
                                .Build();
    ASSERT_EQ(ev.steps.size(), 1u);
    EventStep const& s = ev.steps[0];
    EXPECT_EQ(s.kind, EventStepKind::MoveTo);
    EXPECT_EQ(s.bossStateId, 4);
    EXPECT_EQ(s.bossStateClearMask, DcBossStateBit(3));
    EXPECT_EQ(s.restartOnBossStateMask, DcBossStateBit(2));
    // No other gate is armed by it.
    EXPECT_EQ(s.creatureEntry, 0u);
    EXPECT_EQ(s.instanceDataId, -1);
    EXPECT_EQ(s.persistentDataId, -1);
}

TEST(EventBuilderBossStateTest, PlainGarrisonHasNoBossStateGate)
{
    DungeonEvent const ev = EventBuilder(1, 1, "plain").MoveTo(1.0f, 2.0f, 3.0f).Build();
    EXPECT_EQ(ev.steps[0].bossStateId, -1);
}

TEST(EventBuilderBossStateTest, GateVerdicts)
{
    uint32 const clear = DcBossStateBit(3);                        // DONE
    uint32 const restart = DcBossStateBit(0) | DcBossStateBit(2);  // NOT_STARTED, FAIL
    EXPECT_EQ(DecideBossStateGate(3, clear, restart), BossStateGateVerdict::Clear);
    EXPECT_EQ(DecideBossStateGate(1, clear, restart), BossStateGateVerdict::Hold);
    EXPECT_EQ(DecideBossStateGate(2, clear, restart), BossStateGateVerdict::Restart);
    EXPECT_EQ(DecideBossStateGate(0, clear, restart), BossStateGateVerdict::Restart);
    // Without a restart mask a reset state just holds.
    EXPECT_EQ(DecideBossStateGate(2, clear, 0), BossStateGateVerdict::Hold);
    // Clear wins when a state is in both masks.
    EXPECT_EQ(DecideBossStateGate(3, clear, clear), BossStateGateVerdict::Clear);
    // Out-of-range states never match.
    EXPECT_EQ(DecideBossStateGate(40, ~0u, ~0u), BossStateGateVerdict::Hold);
}

// CarryItem tags the LAST UseGO step with a key item the clicker must hold; the
// click step is otherwise an ordinary UseGameObject.
TEST(DungeonEventBuilderTest, CarryItemTagsOnlyTheLastUseGO)
{
    DungeonEvent e = EventBuilder(1, 1, "e")
                         .UseGO(100, 10.0f)
                         .UseGO(200, 10.0f)
                         .CarryItem(24140)
                         .Build();
    ASSERT_EQ(e.steps.size(), 2u);
    EXPECT_EQ(e.steps[0].itemId, 0u);
    EXPECT_EQ(e.steps[1].kind, EventStepKind::UseGameObject);
    EXPECT_EQ(e.steps[1].goEntry, 200u);
    EXPECT_EQ(e.steps[1].itemId, 24140u);
    EXPECT_FALSE(e.steps[1].reportUse);
}

// Karazhan's urn: mod-individual-progression's go_blackened_urn refuses a clicker
// without the Blackened Urn item (24140), silently, so the intro never started
// and every run stalled at the urn (tp-20260924-004412-1, 5/5).
TEST(DungeonEventBuilderTest, KarazhanUrnClickCarriesTheBlackenedUrn)
{
    DungeonEvent const* ev = DungeonEventRegistry::Find(532, 2);
    ASSERT_NE(ev, nullptr) << "Karazhan (532) event 2 (Nightbane urn) is missing";
    ASSERT_FALSE(ev->steps.empty());
    EventStep const& click = ev->steps[0];
    EXPECT_EQ(click.kind, EventStepKind::UseGameObject);
    EXPECT_EQ(click.goEntry, 194092u);
    EXPECT_EQ(click.itemId, 24140u);
}

// --- DcPackLeash: an event's between-fights pack hold ------------------------
TEST(DcPackLeashTest, FormedUpPartyWalksAndClearsBothClocks)
{
    DcPackLeash::Inputs in;
    in.outside = 0;
    in.nowMs = 50000;
    in.holdSinceMs = 40000;
    in.releasedAtMs = 45000;
    in.holdBudgetMs = 20000;
    in.walkWindowMs = 6000;
    DcPackLeash::Verdict const v = DcPackLeash::Decide(in);
    EXPECT_FALSE(v.hold);
    EXPECT_FALSE(v.timedOut);
    EXPECT_EQ(v.holdSinceMs, 0u);
    EXPECT_EQ(v.releasedAtMs, 0u);
}

TEST(DcPackLeashTest, StragglerStartsAHoldAndKeepsItsClock)
{
    DcPackLeash::Inputs in;
    in.outside = 1;
    in.nowMs = 10000;
    in.holdBudgetMs = 20000;
    in.walkWindowMs = 6000;
    DcPackLeash::Verdict v = DcPackLeash::Decide(in);
    EXPECT_TRUE(v.hold);
    EXPECT_EQ(v.holdSinceMs, 10000u);

    in.nowMs = 25000;
    in.holdSinceMs = v.holdSinceMs;
    v = DcPackLeash::Decide(in);
    EXPECT_TRUE(v.hold);
    EXPECT_EQ(v.holdSinceMs, 10000u) << "the hold keeps its original clock";
}

// A wedged member costs a duty cycle, never the run: hold for the budget, walk
// for the window, then hold again with a fresh budget.
TEST(DcPackLeashTest, WatchdogIsADutyCycleNotALatch)
{
    DcPackLeash::Inputs in;
    in.outside = 1;
    in.holdBudgetMs = 20000;
    in.walkWindowMs = 6000;
    in.holdSinceMs = 10000;
    in.nowMs = 30000;
    DcPackLeash::Verdict v = DcPackLeash::Decide(in);
    EXPECT_FALSE(v.hold);
    EXPECT_TRUE(v.timedOut);
    EXPECT_EQ(v.releasedAtMs, 30000u);
    EXPECT_EQ(v.holdSinceMs, 0u);

    in.holdSinceMs = v.holdSinceMs;
    in.releasedAtMs = v.releasedAtMs;
    in.nowMs = 33000;
    v = DcPackLeash::Decide(in);
    EXPECT_FALSE(v.hold) << "inside the walk window";
    EXPECT_FALSE(v.timedOut) << "the release is reported once";
    EXPECT_EQ(v.releasedAtMs, 30000u);

    in.holdSinceMs = v.holdSinceMs;
    in.releasedAtMs = v.releasedAtMs;
    in.nowMs = 36000;
    v = DcPackLeash::Decide(in);
    EXPECT_TRUE(v.hold) << "window over: the leash re-arms";
    EXPECT_EQ(v.holdSinceMs, 36000u) << "with a fresh budget";
}

TEST(DcPackLeashTest, ClocksSurviveTheMsTimerWrap)
{
    DcPackLeash::Inputs in;
    in.outside = 2;
    in.holdBudgetMs = 20000;
    in.walkWindowMs = 6000;
    in.holdSinceMs = 0xFFFFF000u;  // 4096ms before the wrap
    in.nowMs = 1000;               // 5096ms elapsed
    DcPackLeash::Verdict v = DcPackLeash::Decide(in);
    EXPECT_TRUE(v.hold);
    EXPECT_EQ(v.holdSinceMs, 0xFFFFF000u);

    in.nowMs = 16000;  // 20096ms elapsed
    v = DcPackLeash::Decide(in);
    EXPECT_TRUE(v.timedOut);
}

// Blackrock Depths' Lyceum close-up (DcLyceumCloseUp): in a fight inside the room,
// every member but the tank stands within LEASH of it. Begun past LEASH, the walk
// runs to CLOSE_TO; a member already inside LEASH at rest is left alone.
TEST(DcLyceumCloseUpTest, AMemberInsideTheLeashIsLeftWhereItStands)
{
    using namespace DcLyceumCloseUp;
    EXPECT_FALSE(Decide(1340.0f, -450.0f, 1340.0f, -440.0f, /*closing*/ false).close);  // 10yd
    EXPECT_FALSE(Decide(1340.0f, -455.0f, 1340.0f, -440.0f, /*closing*/ false).close);  // 15yd, on the line
}

TEST(DcLyceumCloseUpTest, AMemberPastTheLeashWalksBackOnItsOwnSideOfTheTank)
{
    using namespace DcLyceumCloseUp;
    Verdict const v = Decide(1340.0f, -465.0f, 1340.0f, -440.0f, /*closing*/ false);  // 25yd south
    ASSERT_TRUE(v.close);
    EXPECT_NEAR(Dist2d(v.x, v.y, 1340.0f, -440.0f), AIM, 0.01f);
    EXPECT_LT(v.y, -440.0f) << "stays south of the tank, never walks through the adds";
    EXPECT_NEAR(v.x, 1340.0f, 0.01f);
}

TEST(DcLyceumCloseUpTest, AWalkBackRunsToCloseToNotJustInsideTheLeash)
{
    using namespace DcLyceumCloseUp;
    // 12yd: inside LEASH, but a member already closing keeps walking...
    EXPECT_TRUE(Decide(1340.0f, -452.0f, 1340.0f, -440.0f, /*closing*/ true).close);
    // ...until it is inside CLOSE_TO.
    EXPECT_FALSE(Decide(1340.0f, -448.0f, 1340.0f, -440.0f, /*closing*/ true).close);
    EXPECT_LT(AIM, CLOSE_TO) << "arriving reads closed-up at once";
    EXPECT_LT(CLOSE_TO, LEASH) << "hysteresis";
}

TEST(DcLyceumCloseUpTest, ChasingAStrayOutsideTheLeashIsRefused)
{
    using namespace DcLyceumCloseUp;
    EXPECT_FALSE(ChaseLeavesThePack(1345.0f, -440.0f, 1340.0f, -440.0f));
    EXPECT_TRUE(ChaseLeavesThePack(1365.0f, -440.0f, 1340.0f, -440.0f));
}

TEST(DcLyceumCloseUpTest, TheRoomIsTheLyceumBoxAndBothAnchorsAreInIt)
{
    namespace B = DcBlackrockDepths;
    using DcLyceumCloseUp::InRoom;
    EXPECT_TRUE(InRoom(B::LYCEUM_ENTRY_X, B::LYCEUM_ENTRY_Y, B::LYCEUM_ENTRY_Z));
    EXPECT_TRUE(InRoom(B::BRAZIER_S_X, B::BRAZIER_S_Y, B::BRAZIER_S_Z));
    EXPECT_TRUE(InRoom(B::BRAZIER_N_X, B::BRAZIER_N_Y, B::BRAZIER_N_Z));
    EXPECT_FALSE(InRoom(B::MAGMUS_X, B::MAGMUS_Y, B::MAGMUS_Z)) << "the Iron Hall is not the Lyceum";
    EXPECT_FALSE(InRoom(B::TOMB_HOLD_X, B::TOMB_HOLD_Y, B::TOMB_HOLD_Z));
    // The fight rule is tighter than the walking one.
    EXPECT_LT(DcLyceumCloseUp::LEASH, B::LYCEUM_PACK_LEASH);
}
