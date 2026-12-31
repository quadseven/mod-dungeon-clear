/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "gtest/gtest.h"

#include "DcRestFloorDecision.h"
#include "DcSourceScan.h"
#include "DungeonClearTuning.h"

#include <string>

using namespace DcRestFloorDecision;

namespace
{
    // The live stock floors: AiPlayerbot.AlmostFullHealth 85, HighMana 65.
    constexpr float kHp = 85.0f;
    constexpr float kMp = 65.0f;

    Member Mage()   { Member m; m.role = Role::Damage; m.usesMana = true; return m; }
    Member Priest() { Member m; m.role = Role::Healer; m.usesMana = true; return m; }
    Member Warrior(){ Member m; m.role = Role::Tank;   m.usesMana = false; return m; }
    Member Rogue()  { Member m; m.role = Role::Damage; m.usesMana = false; return m; }

    bool Meets(Member const& m, float hp, float mp, Risk r)
    {
        Floors const f = FloorsFor(m, kHp, kMp, r);
        return hp >= f.hp && (!m.usesMana || mp >= f.mp);
    }
}

// ---- the live case --------------------------------------------------------------

TEST(DcRestFloorTest, MageAtSixtyFourPercentDoesNotHoldABossAfterTrash)
{
    // The configured HighMana floor is 65. Boss readiness should keep the
    // healer at that reserve without making a damage mage wait for it.
    EXPECT_FALSE(Meets(Mage(), 100.0f, 63.7f, Risk::Hard));
    EXPECT_TRUE(Meets(Mage(), 100.0f, 63.7f, Risk::Boss));
    EXPECT_TRUE(Meets(Mage(), 100.0f, 63.7f, Risk::Easy));
    EXPECT_TRUE(Meets(Mage(), 100.0f, 63.7f, Risk::Normal));
}

TEST(DcRestFloorTest, ClassifiesTheStockadeAsEasy)
{
    // Lowest party level 35 against the highest Stockade boss, level 29.
    EXPECT_EQ(Risk::Easy, ClassifyRisk(false, false, 35, 29));
}

// ---- risk classification --------------------------------------------------------

TEST(DcRestFloorTest, BossPullUsesRoleFloorsWhileRaidsRemainHard)
{
    EXPECT_EQ(Risk::Boss, ClassifyRisk(true, false, 60, 20));
    EXPECT_EQ(Risk::Hard, ClassifyRisk(false, true, 60, 20));
    EXPECT_EQ(Risk::Boss, ClassifyRisk(true, false, 35, 29));
}

TEST(DcRestFloorTest, PartyAtOrBelowTheBossIsHard)
{
    EXPECT_EQ(Risk::Hard, ClassifyRisk(false, false, 80, 82));   // heroic
    EXPECT_EQ(Risk::Hard, ClassifyRisk(false, false, 30, 30));
}

TEST(DcRestFloorTest, ALeadOfFourIsNormalAndFiveIsEasy)
{
    EXPECT_EQ(Risk::Normal, ClassifyRisk(false, false, 34, 30));
    EXPECT_EQ(Risk::Easy, ClassifyRisk(false, false, 35, 30));
    EXPECT_EQ(Risk::Normal, ClassifyRisk(false, false, 31, 30));
}

TEST(DcRestFloorTest, UnknownLevelsAreNormalNotEasy)
{
    EXPECT_EQ(Risk::Normal, ClassifyRisk(false, false, 35, 0));
    EXPECT_EQ(Risk::Normal, ClassifyRisk(false, false, 0, 29));
}

// ---- hard changes nothing -------------------------------------------------------

TEST(DcRestFloorTest, HardKeepsTheConfiguredFloorsForEveryRole)
{
    for (Member const& m : {Mage(), Priest(), Warrior(), Rogue()})
    {
        Floors const f = FloorsFor(m, kHp, kMp, Risk::Hard);
        EXPECT_FLOAT_EQ(kHp, f.hp);
        EXPECT_FLOAT_EQ(m.usesMana ? kMp : 0.0f, f.mp);
    }
}

TEST(DcRestFloorTest, BossKeepsHealerReserveButLetsOtherManaUsersStartAtHalf)
{
    Floors const healer = FloorsFor(Priest(), kHp, kMp, Risk::Boss);
    Floors const damage = FloorsFor(Mage(), kHp, kMp, Risk::Boss);
    Member manaTank = Mage();
    manaTank.role = Role::Tank;
    Floors const tankMana = FloorsFor(manaTank, kHp, kMp, Risk::Boss);

    EXPECT_FLOAT_EQ(kHp, healer.hp);
    EXPECT_FLOAT_EQ(kMp, healer.mp);
    EXPECT_FLOAT_EQ(kHp, damage.hp);
    EXPECT_FLOAT_EQ(kBossDamageMana, damage.mp);
    EXPECT_FLOAT_EQ(kBossTankMana, tankMana.mp);
    EXPECT_TRUE(Meets(Mage(), 100.0f, 50.0f, Risk::Boss));
    EXPECT_FALSE(Meets(Priest(), 100.0f, 64.9f, Risk::Boss));
    EXPECT_FALSE(Meets(Mage(), 100.0f, 49.9f, Risk::Boss));
}

TEST(DcRestFloorTest, BossManaFloorsNeverRaiseAnOperatorFloor)
{
    Floors const healer = FloorsFor(Priest(), kHp, 40.0f, Risk::Boss);
    Floors const damage = FloorsFor(Mage(), kHp, 40.0f, Risk::Boss);

    EXPECT_FLOAT_EQ(40.0f, healer.mp);
    EXPECT_FLOAT_EQ(40.0f, damage.mp);
}

// ---- the healer is the insurance ------------------------------------------------

TEST(DcRestFloorTest, HealerKeepsTheHighestManaFloorAtEveryRisk)
{
    Member const p = Priest();
    EXPECT_GT(FloorsFor(p, kHp, kMp, Risk::Normal).mp, FloorsFor(Mage(), kHp, kMp, Risk::Normal).mp);
    EXPECT_GT(FloorsFor(p, kHp, kMp, Risk::Easy).mp, FloorsFor(Mage(), kHp, kMp, Risk::Easy).mp);
    EXPECT_FLOAT_EQ(kHealerEasyMana, FloorsFor(p, kHp, kMp, Risk::Easy).mp);
}

TEST(DcRestFloorTest, AHealerBelowItsFloorStillHoldsAnEasyPull)
{
    EXPECT_FALSE(Meets(Priest(), 100.0f, 35.0f, Risk::Easy));
    EXPECT_TRUE(Meets(Priest(), 100.0f, 51.0f, Risk::Easy));
    EXPECT_FALSE(Meets(Priest(), 100.0f, 45.0f, Risk::Easy));
    EXPECT_FALSE(Meets(Priest(), 100.0f, 55.0f, Risk::Normal));
}

// ---- the tank spends HP first ---------------------------------------------------

TEST(DcRestFloorTest, TankHpFloorRelaxesLastAndNeverBelowSeventyFive)
{
    EXPECT_FLOAT_EQ(kTankEasyHp, FloorsFor(Warrior(), kHp, kMp, Risk::Easy).hp);
    EXPECT_GT(FloorsFor(Warrior(), kHp, kMp, Risk::Easy).hp, FloorsFor(Rogue(), kHp, kMp, Risk::Easy).hp);
    EXPECT_FALSE(Meets(Warrior(), 70.0f, 0.0f, Risk::Easy));
}

// ---- a lower configured floor always wins ---------------------------------------

TEST(DcRestFloorTest, NeverRaisesAConfiguredFloor)
{
    Floors const f = FloorsFor(Priest(), 50.0f, 30.0f, Risk::Normal);
    EXPECT_FLOAT_EQ(50.0f, f.hp);
    EXPECT_FLOAT_EQ(30.0f, f.mp);
}

TEST(DcRestFloorTest, NonManaUserHasNoManaFloor)
{
    EXPECT_FLOAT_EQ(0.0f, FloorsFor(Warrior(), kHp, kMp, Risk::Hard).mp);
    EXPECT_FLOAT_EQ(0.0f, FloorsFor(Rogue(), kHp, kMp, Risk::Easy).mp);
}

// ---- nothing to drink -----------------------------------------------------------

TEST(DcRestFloorTest, DamageDealerWithNoDrinkIsCappedEvenOnABossPull)
{
    Member m = Mage();
    m.canDrink = false;
    EXPECT_FLOAT_EQ(kNoDrinkDamageCap, FloorsFor(m, kHp, kMp, Risk::Hard).mp);
    // and the cap does not touch a mage that can drink
    EXPECT_FLOAT_EQ(kMp, FloorsFor(Mage(), kHp, kMp, Risk::Hard).mp);
}

TEST(DcRestFloorTest, TankWithNoDrinkUsesTheLowerReserveOnABossPull)
{
    Member tank = Mage();
    tank.role = Role::Tank;
    tank.canDrink = false;
    EXPECT_FLOAT_EQ(kNoDrinkTankCap, FloorsFor(tank, kHp, kMp, Risk::Boss).mp);
    EXPECT_FLOAT_EQ(kNoDrinkTankCap, FloorsFor(tank, kHp, kMp, Risk::Hard).mp);
    tank.canDrink = true;
    EXPECT_FLOAT_EQ(kBossTankMana, FloorsFor(tank, kHp, kMp, Risk::Boss).mp);
}

TEST(DcRestFloorTest, HealerWithNoDrinkIsBoundedAtTheHealerCapAtEveryRisk)
{
    // mod-dungeon-clear#128: a no-drink paladin healer held the full 65 to 80
    // floor until the 180s ceiling ended the run, seven times in one party.
    Member p = Priest();
    p.canDrink = false;
    for (Risk r : {Risk::Easy, Risk::Normal, Risk::Boss, Risk::Hard})
        EXPECT_FLOAT_EQ(kNoDrinkHealerCap, FloorsFor(p, kHp, kMp, r).mp);
    // The cap never raises an operator floor that is already lower.
    EXPECT_FLOAT_EQ(30.0f, FloorsFor(p, kHp, 30.0f, Risk::Hard).mp);
    // A healer that can drink keeps the floors it had.
    EXPECT_FLOAT_EQ(kMp, FloorsFor(Priest(), kHp, kMp, Risk::Hard).mp);
    EXPECT_FLOAT_EQ(kHealerNormalMana, FloorsFor(Priest(), kHp, kMp, Risk::Normal).mp);
}

TEST(DcRestFloorTest, ANoDrinkHealerBelowTheCapStillHoldsTheGate)
{
    // The bound is not a waiver: a near-empty healer never pulls, and health is
    // untouched.
    Member p = Priest();
    p.canDrink = false;
    EXPECT_FALSE(Meets(p, 100.0f, 25.0f, Risk::Hard));
    EXPECT_TRUE(Meets(p, 100.0f, 41.0f, Risk::Hard));
    EXPECT_FALSE(Meets(p, 40.0f, 100.0f, Risk::Hard));
    EXPECT_FLOAT_EQ(kHp, FloorsFor(p, kHp, kMp, Risk::Hard).hp);
}

TEST(DcRestFloorTest, ALowLevelHealerWithNoDrinkStillRegensToTheFloor)
{
    Member p = Priest();
    p.canDrink = false;
    EXPECT_FLOAT_EQ(kMp, FloorsFor(p, kHp, kMp, ClassifyRisk(false, false, 18, 20)).mp);
}

// ---- the damage-mana waiver (issue 102) -------------------------------------------

TEST(DcRestFloorTest, AWaivedDamageDealerHasNoManaFloorAtAnyRisk)
{
    // Live, run 4747 (Scarlet Library): Grunty, a level 53 hunter with no drink in
    // a level 35 to 38 party, held the wait twice at Arcanist Doan and the run was
    // ended both times. Once the wait has gone on without its mana, the hunter
    // holds nothing, whatever the next fight is.
    Member hunter = Mage();
    hunter.canDrink = false;
    hunter.manaWaived = true;
    for (Risk r : {Risk::Easy, Risk::Normal, Risk::Boss, Risk::Hard, Risk::LowLevel})
    {
        EXPECT_FLOAT_EQ(0.0f, FloorsFor(hunter, kHp, kMp, r).mp);
        EXPECT_TRUE(Meets(hunter, 100.0f, 14.0f, r));
    }
    // A drink in the bags changes nothing about a waiver.
    hunter.canDrink = true;
    EXPECT_FLOAT_EQ(0.0f, FloorsFor(hunter, kHp, kMp, Risk::Hard).mp);
}

TEST(DcRestFloorTest, TheWaiverNeverTouchesHealersTanksOrHealth)
{
    Member priest = Priest();
    priest.manaWaived = true;
    EXPECT_FLOAT_EQ(kMp, FloorsFor(priest, kHp, kMp, Risk::Hard).mp);
    EXPECT_FALSE(Meets(priest, 100.0f, 30.0f, Risk::Boss));

    Member tank = Mage();
    tank.role = Role::Tank;
    tank.manaWaived = true;
    EXPECT_FLOAT_EQ(kBossTankMana, FloorsFor(tank, kHp, kMp, Risk::Boss).mp);

    // Health stays held for the waived damage dealer.
    Member hunter = Mage();
    hunter.manaWaived = true;
    EXPECT_FLOAT_EQ(kHp, FloorsFor(hunter, kHp, kMp, Risk::Hard).hp);
    EXPECT_FALSE(Meets(hunter, 40.0f, 100.0f, Risk::Hard));
}

TEST(DcRestFloorTest, WithoutTheWaiverANoDrinkDamageDealerStillWaits)
{
    // The waiver is the only thing that drops the floor: the ordinary no-drink
    // damage dealer keeps its 50% cap, so a fresh wait still lets it regenerate.
    Member hunter = Mage();
    hunter.canDrink = false;
    EXPECT_FALSE(Meets(hunter, 100.0f, 14.0f, Risk::Boss));
    EXPECT_FLOAT_EQ(kNoDrinkDamageCap, FloorsFor(hunter, kHp, kMp, Risk::Hard).mp);
}


// ---- readiness-scaled Leeroy ceiling --------------------------------------------

TEST(DcReadinessCeilingTest, ReadyPartyKeepsTheCeiling)
{
    EXPECT_EQ(15u, ReadinessScaledCeilingThirds(15, Readiness{}));
}

TEST(DcReadinessCeilingTest, ALowHealerShrinksTheCeiling)
{
    Readiness r;
    r.healerManaPct = 20.0f;
    EXPECT_EQ(6u, ReadinessScaledCeilingThirds(15, r));
    r.healerManaPct = 45.0f;
    EXPECT_EQ(11u, ReadinessScaledCeilingThirds(15, r));
    r.healerManaPct = 50.0f;
    EXPECT_EQ(15u, ReadinessScaledCeilingThirds(15, r));
}

TEST(DcReadinessCeilingTest, AHurtTankShrinksTheCeiling)
{
    Readiness r;
    r.tankHpPct = 55.0f;
    EXPECT_EQ(8u, ReadinessScaledCeilingThirds(15, r));
    r.tankHpPct = 75.0f;
    EXPECT_EQ(12u, ReadinessScaledCeilingThirds(15, r));
}

TEST(DcReadinessCeilingTest, AFightAlreadyOnAndAnUnreadyGateEachCost)
{
    Readiness r;
    r.membersFighting = 2;
    EXPECT_EQ(11u, ReadinessScaledCeilingThirds(15, r));
    r.membersFighting = 1;
    EXPECT_EQ(15u, ReadinessScaledCeilingThirds(15, r));
    r.gateNotReady = true;
    EXPECT_EQ(11u, ReadinessScaledCeilingThirds(15, r));
}

TEST(DcReadinessCeilingTest, NeverBelowOneElite)
{
    Readiness r;
    r.healerManaPct = 5.0f;
    r.tankHpPct = 20.0f;
    r.membersFighting = 4;
    r.gateNotReady = true;
    EXPECT_EQ(3u, ReadinessScaledCeilingThirds(15, r));
    EXPECT_EQ(3u, ReadinessScaledCeilingThirds(3, r));
    EXPECT_EQ(0u, ReadinessScaledCeilingThirds(0, r));
}

TEST(DcReadinessCeilingTest, TheStockadeWipeIsAdvancedNotLeeroy)
{
    // The live wipe: a four-mob inmate pack (weight 12 thirds) against a ceiling
    // of 13, with the healer low, the tank hurt and two members already fighting.
    // Full readiness says Leeroy; this readiness must say set it up.
    unsigned const weight = 12;
    EXPECT_LE(weight, ReadinessScaledCeilingThirds(13, Readiness{}));
    Readiness r;
    r.healerManaPct = 35.0f;
    r.tankHpPct = 70.0f;
    r.membersFighting = 2;
    r.gateNotReady = true;
    EXPECT_GT(weight, ReadinessScaledCeilingThirds(13, r));
}


TEST(DcReadinessCeilingTest, ADeadMemberAndALowCasterCost)
{
    Readiness r;
    r.membersDown = 1;
    EXPECT_EQ(9u, ReadinessScaledCeilingThirds(15, r));
    r = Readiness{};
    r.lowestManaPct = 10.0f;
    EXPECT_EQ(13u, ReadinessScaledCeilingThirds(15, r));
}

TEST(DcReadinessCeilingTest, AnEdgePullNeedsFullReadiness)
{
    // The live pull: weight 12/3 against 13/3, ADVANCED-or-LEEROY hinged on
    // nothing but the static ceiling. Rested: a face-pull. Anything short of
    // full readiness: a set-up.
    EXPECT_FALSE(ShouldSetUp(12, 13, Readiness{}));
    Readiness r;
    r.lowestManaPct = 35.0f;
    EXPECT_TRUE(ShouldSetUp(12, 13, r));
    r = Readiness{};
    r.healerManaPct = 70.0f;
    EXPECT_TRUE(ShouldSetUp(12, 13, r));
    r = Readiness{};
    r.membersFighting = 1;
    EXPECT_TRUE(ShouldSetUp(12, 13, r));
}

TEST(DcReadinessCeilingTest, AWellInsideThePullIsNotHeldByTheMargin)
{
    Readiness r;
    r.lowestManaPct = 35.0f;   // short of full readiness
    EXPECT_FALSE(ShouldSetUp(6, 13, r));    // 46% of the ceiling
    EXPECT_FALSE(ShouldSetUp(11, 13, r));   // 84.6%, just inside the margin
    EXPECT_TRUE(ShouldSetUp(12, 13, r));    // 92%
}

TEST(DcReadinessCeilingTest, OverTheScaledCeilingIsAlwaysASetUp)
{
    EXPECT_TRUE(ShouldSetUp(14, 13, Readiness{}));
}

// ---- low-level ceiling: the tank's body -------------------------------------

TEST(DcPullSizeTest, LowLevelCeilingFollowsTheTanksHealth)
{
    // 3 * hp / (16 * mob level) thirds. A 650 health tank against level 19
    // elites holds two; a 350 health one holds one.
    EXPECT_EQ(6u, TankHpCeilingThirds(15, 19, 650, 19));
    EXPECT_EQ(3u, TankHpCeilingThirds(15, 16, 350, 19));
    // Ragefire: a level 17 warrior at 450 health against level 14 troggs.
    EXPECT_EQ(6u, TankHpCeilingThirds(10, 17, 450, 14));
}

TEST(DcPullSizeTest, LowLevelCeilingNeverRaisesNorDropsUnderOneElite)
{
    EXPECT_EQ(9u, TankHpCeilingThirds(9, 25, 5000, 20));  // never above the ceiling given
    EXPECT_EQ(3u, TankHpCeilingThirds(15, 12, 100, 14));  // never under one elite
}

TEST(DcPullSizeTest, LowLevelCeilingLeavesHigherLevelsAndUnknownsAlone)
{
    EXPECT_EQ(15u, TankHpCeilingThirds(15, 30, 350, 19));  // at the line: unchanged
    EXPECT_EQ(15u, TankHpCeilingThirds(15, 60, 350, 62));
    EXPECT_EQ(15u, TankHpCeilingThirds(15, 0, 350, 19));   // unknown level
    EXPECT_EQ(15u, TankHpCeilingThirds(15, 19, 0, 19));    // unknown health
    EXPECT_EQ(15u, TankHpCeilingThirds(15, 19, 350, 0));   // unknown mob level
}

// ---- pull size: the third verdict -------------------------------------------

TEST(DcPullSizeTest, UnderTheOversizeLineKeepsTheTwoWayVerdict)
{
    Readiness ready;
    EXPECT_EQ(PullSize::FacePull, ClassifyPullSize(6, 6, 9, ready, kNeverWholePct));
    EXPECT_EQ(PullSize::SetUp, ClassifyPullSize(12, 12, 9, ready, kNeverWholePct));  // 1.33x
    EXPECT_EQ(PullSize::SetUp, ClassifyPullSize(9, 9, 6, ready, kNeverWholePct));    // exactly 1.5x
}

TEST(DcPullSizeTest, RagefireEightTroggsAreNeverPulledWhole)
{
    // Run 205: packs of 4 to 8 troggs, the tank at 450 health, ceiling 6 thirds
    // after the tank cap. Eight troggs clumped inside one assist hop: the tag
    // brings all 24 thirds, four times the ceiling.
    Readiness ready;
    EXPECT_EQ(PullSize::TooBig, ClassifyPullSize(24, 24, 6, ready, kNeverWholePct));
    EXPECT_EQ(PullSize::TooBig, ClassifyPullSize(15, 15, 6, ready, kNeverWholePct));
    EXPECT_TRUE(PullSizeHolds(PullSize::TooBig, false));
    EXPECT_TRUE(PullSizeHolds(PullSize::TooBig, true));
}

TEST(DcPullSizeTest, ARoomClearThatGaveUpReleasesATooBigHold)
{
    // Emperor Dagran Thaurissan's throne room (live, 2026-11-11): a 32-strong
    // Senator pack reads TooBig, which holds for good. Room clear gave up with 47
    // left and pulled the boss anyway, but the tank stood planted in front of the
    // pack until a `dc skip` skipped the Emperor and ended the run. Once the room
    // clear has given up, neither a TooBig nor a Wait hold may stand.
    Readiness ready;
    EXPECT_EQ(PullSize::TooBig, ClassifyPullSize(56, 56, 15, ready, kNeverWholePct));
    EXPECT_TRUE(PullSizeHolds(PullSize::TooBig, false, false));
    EXPECT_FALSE(PullSizeHolds(PullSize::TooBig, false, true));
    EXPECT_FALSE(PullSizeHolds(PullSize::Wait, false, true));
}

TEST(DcPullSizeTest, AFourTroggClumpWaitsForRestThenIsSetUp)
{
    // Healer at 40%: the scaled ceiling is 4 of 6. Twelve thirds is three
    // times that, the tag is no smaller, and it sits at exactly twice the full
    // ceiling, so it is held until the party rests, never face-pulled.
    Readiness tired;
    tired.healerManaPct = 40.0f;
    EXPECT_EQ(4u, ReadinessScaledCeilingThirds(6, tired));
    EXPECT_EQ(PullSize::Wait, ClassifyPullSize(12, 12, 6, tired, kNeverWholePct));
    EXPECT_TRUE(PullSizeHolds(PullSize::Wait, false));
    EXPECT_FALSE(PullSizeHolds(PullSize::Wait, true));  // budget spent: set it up
}

TEST(DcPullSizeTest, ASplitPullTakesOnlyWhatTheTagBrings)
{
    // Fifteen thirds counted for a fight on top of the pack, but a ranged tag
    // of the nearest mob brings two elites: the set-up pull takes those.
    Readiness ready;
    EXPECT_EQ(PullSize::SetUp, ClassifyPullSize(15, 6, 6, ready, kNeverWholePct));
    EXPECT_FALSE(PullSizeHolds(PullSize::SetUp, false));
}

TEST(DcPullSizeTest, ANeverCapOfZeroOnlyWaits)
{
    Readiness ready;
    EXPECT_EQ(PullSize::Wait, ClassifyPullSize(24, 24, 6, ready, 0));
}

// ---- power type: only a mana user waits on mana -----------------------------

namespace
{
    // A member as DcPartyState builds it: usesMana from its current power and form.
    Member Built(Power power, bool druid, Role role)
    {
        Member m;
        m.role = role;
        m.usesMana = GatesOnMana(power, druid, role);
        m.canDrink = false;
        return m;
    }

    void ExpectNeverBlocksOnMana(Member const& m)
    {
        for (Risk r : {Risk::Easy, Risk::Normal, Risk::Boss, Risk::Hard, Risk::LowLevel})
        {
            EXPECT_FLOAT_EQ(0.0f, FloorsFor(m, kHp, kMp, r).mp);
            EXPECT_TRUE(Meets(m, 100.0f, 0.0f, r));
        }
    }
}

TEST(DcRestFloorTest, AWarriorTankNeverBlocksAPullOnMana)
{
    // Rage starts at 0 out of combat; waiting for it would wait forever.
    EXPECT_FALSE(GatesOnMana(Power::Rage, false, Role::Tank));
    ExpectNeverBlocksOnMana(Built(Power::Rage, false, Role::Tank));
}

TEST(DcRestFloorTest, ARogueNeverBlocksAPullOnMana)
{
    EXPECT_FALSE(GatesOnMana(Power::Energy, false, Role::Damage));
    ExpectNeverBlocksOnMana(Built(Power::Energy, false, Role::Damage));
}

TEST(DcRestFloorTest, ABearFormDruidTankNeverBlocksAPullOnMana)
{
    // In bear form its mana is hidden and it cannot drink; judged by health only.
    EXPECT_FALSE(GatesOnMana(Power::Rage, true, Role::Tank));
    ExpectNeverBlocksOnMana(Built(Power::Rage, true, Role::Tank));
    // Out of form between pulls it still tanks on rage: its mana stays irrelevant.
    EXPECT_FALSE(GatesOnMana(Power::Mana, true, Role::Tank));
    // Health still gates it.
    EXPECT_FALSE(Meets(Built(Power::Rage, true, Role::Tank), 50.0f, 0.0f, Risk::LowLevel));
}

TEST(DcRestFloorTest, ManaUsersAndAShapeshiftedDruidHealerStillWaitOnMana)
{
    EXPECT_TRUE(GatesOnMana(Power::Mana, false, Role::Healer));   // priest
    EXPECT_TRUE(GatesOnMana(Power::Mana, false, Role::Damage));   // mage, warlock, hunter
    EXPECT_TRUE(GatesOnMana(Power::Mana, false, Role::Tank));     // paladin tank
    EXPECT_TRUE(GatesOnMana(Power::Energy, true, Role::Healer));  // shifts out to heal
    EXPECT_FALSE(GatesOnMana(Power::Energy, true, Role::Damage)); // cat-form druid
}

// ---- low level: rest to the configured floor ---------------------------------

TEST(DcRestFloorTest, ALowLevelPartyRestsToTheConfiguredFloor)
{
    // wow-overseer#575: casters pulled at a 50% median with no drinks. Under
    // level 30 the stock floors hold for every role, boss or trash.
    EXPECT_EQ(Risk::LowLevel, ClassifyRisk(false, false, 18, 20));
    EXPECT_EQ(Risk::LowLevel, ClassifyRisk(false, false, 18, 15));
    EXPECT_EQ(Risk::LowLevel, ClassifyRisk(true, false, 19, 20));
    EXPECT_EQ(Risk::Easy, ClassifyRisk(false, false, 25, 18));    // clearly over it
    EXPECT_EQ(Risk::Hard, ClassifyRisk(false, true, 18, 20));     // raids unchanged

    Risk const r = ClassifyRisk(true, false, 19, 20);
    EXPECT_FLOAT_EQ(kMp, FloorsFor(Mage(), kHp, kMp, r).mp);
    EXPECT_FLOAT_EQ(kMp, FloorsFor(Priest(), kHp, kMp, r).mp);
    EXPECT_FLOAT_EQ(kHp, FloorsFor(Warrior(), kHp, kMp, r).hp);
}

TEST(DcRestFloorTest, ALowLevelCasterWithNoDrinkStillRegensToTheFloor)
{
    Member mage = Mage();
    mage.canDrink = false;
    EXPECT_FLOAT_EQ(kMp, FloorsFor(mage, kHp, kMp, ClassifyRisk(false, false, 18, 20)).mp);
    // A mana tank with no drink keeps its bounded wait (#12).
    Member pally;
    pally.role = Role::Tank;
    pally.usesMana = true;
    pally.canDrink = false;
    EXPECT_FLOAT_EQ(kNoDrinkTankCap,
                    FloorsFor(pally, kHp, kMp, ClassifyRisk(false, false, 18, 20)).mp);
}

// ---- whose mana is the healer's ----------------------------------------------

TEST(DcRestFloorTest, TheSeatedHealerIsReadEvenWithoutAHealStrategy)
{
    // Cave's Retribution paladin in the healer seat: no heal strategy, so the
    // gate read 100% at every pull. The seat is read now.
    HealerCandidate ret;
    ret.seatedHealer = true;
    ret.manaPct = 30.0f;
    HealerCandidate mage;
    mage.manaPct = 10.0f;
    EXPECT_FLOAT_EQ(30.0f, HealerManaPct({ret, mage}));
}

TEST(DcRestFloorTest, TheSeatWinsElseAHealStrategyElseNobody)
{
    HealerCandidate seat;
    seat.seatedHealer = true;
    seat.manaPct = 70.0f;
    HealerCandidate shaman;
    shaman.healStrategy = true;
    shaman.manaPct = 20.0f;
    EXPECT_FLOAT_EQ(70.0f, HealerManaPct({seat, shaman}));
    EXPECT_FLOAT_EQ(20.0f, HealerManaPct({shaman}));
    HealerCandidate dps;
    EXPECT_LT(HealerManaPct({dps}), 0.0f);
    EXPECT_LT(HealerManaPct({}), 0.0f);
}

// ---- an operator's floor and a healer who cannot drink (mod-dungeon-clear#134) -----
//
// Live, run 1827951 (Blackrock Depths): the realm sets DungeonClear.RestManaPct = 50,
// so the gate is not scaled and the #128 cap never reached a healer. A paladin
// healer with no drink was held to the full 50 and the run ended twice at the Ring
// of Law ("never became ready after 180s", 54 minutes at three bosses).

namespace
{
    Member NoDrinkHealer()
    {
        Member p = Priest();
        p.canDrink = false;
        return p;
    }
}

TEST(DcRestFloorTest, AnOperatorFloorIsHeldVerbatimForAMemberThatCanDrink)
{
    // 50 is the realm's RestManaPct; the stock Easy floor for a healer is also 50,
    // so use 65 to see that the risk scaling is skipped.
    Member p = Priest();
    p.ordered = true;
    EXPECT_FLOAT_EQ(kMp, FloorsFor(p, kHp, kMp, Risk::Easy).mp);
    EXPECT_FLOAT_EQ(kHp, FloorsFor(p, kHp, kMp, Risk::Easy).hp);
    Member mage = Mage();
    mage.ordered = true;
    EXPECT_FLOAT_EQ(kMp, FloorsFor(mage, kHp, kMp, Risk::Boss).mp);
}

TEST(DcRestFloorTest, AnOperatorFloorDoesNotHoldANoDrinkHealerAboveTheCap)
{
    Member p = NoDrinkHealer();
    p.ordered = true;
    for (Risk r : {Risk::Easy, Risk::Normal, Risk::Boss, Risk::Hard})
        EXPECT_FLOAT_EQ(kNoDrinkHealerCap, FloorsFor(p, kHp, 50.0f, r).mp);
    // Below the cap the healer still holds the gate, and a low operator floor wins.
    EXPECT_FALSE(FloorsFor(p, kHp, 50.0f, Risk::Hard).mp <= 30.0f);
    EXPECT_FLOAT_EQ(30.0f, FloorsFor(p, kHp, 30.0f, Risk::Hard).mp);
    // A low-level healer regenerates in seconds: the order stands.
    EXPECT_FLOAT_EQ(50.0f, FloorsFor(p, kHp, 50.0f, Risk::LowLevel).mp);
}

TEST(DcRestFloorTest, AnOperatorFloorStillBoundsANoDrinkDamageDealerAndTank)
{
    Member mage = Mage();
    mage.canDrink = false;
    mage.ordered = true;
    EXPECT_FLOAT_EQ(kNoDrinkDamageCap, FloorsFor(mage, kHp, kMp, Risk::Hard).mp);
    Member tank = Mage();
    tank.role = Role::Tank;
    tank.canDrink = false;
    tank.ordered = true;
    EXPECT_FLOAT_EQ(kNoDrinkTankCap, FloorsFor(tank, kHp, kMp, Risk::Hard).mp);
}

TEST(DcRestFloorTest, AWaivedNoDrinkHealerNeedsOnlyTheWaivedFloor)
{
    // After a whole ceiling the run goes on: the healer pulls from a bounded low
    // bar instead of ending the run, at every risk but LowLevel, scaled or ordered.
    for (bool ordered : {false, true})
    {
        Member p = NoDrinkHealer();
        p.manaWaived = true;
        p.ordered = ordered;
        for (Risk r : {Risk::Easy, Risk::Normal, Risk::Boss, Risk::Hard})
        {
            EXPECT_FLOAT_EQ(kNoDrinkHealerWaivedFloor, FloorsFor(p, kHp, 50.0f, r).mp);
            EXPECT_TRUE(FloorsFor(p, kHp, 50.0f, r).mp <= kNoDrinkHealerWaivedFloor);
        }
    }
}

TEST(DcRestFloorTest, AWaivedNoDrinkHealerBelowTheWaivedFloorStillHoldsTheGate)
{
    Member p = NoDrinkHealer();
    p.manaWaived = true;
    p.ordered = true;
    Floors const f = FloorsFor(p, kHp, 50.0f, Risk::Hard);
    EXPECT_GT(f.mp, 24.0f);
    EXPECT_LE(f.mp, 25.0f);
    // Health is never waived.
    EXPECT_FLOAT_EQ(kHp, f.hp);
}

TEST(DcRestFloorTest, TheHealerWaiverNeverTouchesAHealerThatCanDrink)
{
    Member p = Priest();
    p.manaWaived = true;
    p.ordered = true;
    EXPECT_FLOAT_EQ(kMp, FloorsFor(p, kHp, kMp, Risk::Hard).mp);
}

// ---- a dry damage dealer does not pull a boss into chain range (#156) ------------

namespace
{
    Readiness DryMage()
    {
        Readiness r;
        r.lowestManaPct = 12.0f;
        r.lowestDamageManaPct = 12.0f;
        return r;
    }
}

TEST(DcRestFloorTest, ADryDamageDealerWaitsWhenABossIsInChainRange)
{
    // The Stilgiss room: the mage at 12 percent, Fineous within chain range.
    EXPECT_EQ(PullSize::Wait, HoldDryPartyFromChainedBoss(PullSize::FacePull, true, DryMage()));
    EXPECT_EQ(PullSize::Wait, HoldDryPartyFromChainedBoss(PullSize::SetUp, true, DryMage()));
}

TEST(DcRestFloorTest, TheDrinkHoldIsBoundedByTheWaitBudget)
{
    PullSize const held = HoldDryPartyFromChainedBoss(PullSize::FacePull, true, DryMage());
    EXPECT_TRUE(PullSizeHolds(held, /*waitExpired*/ false));
    EXPECT_FALSE(PullSizeHolds(held, /*waitExpired*/ true));
}

TEST(DcRestFloorTest, NoBossInChainRangeLeavesTheVerdictAlone)
{
    EXPECT_EQ(PullSize::FacePull, HoldDryPartyFromChainedBoss(PullSize::FacePull, false, DryMage()));
    EXPECT_EQ(PullSize::SetUp, HoldDryPartyFromChainedBoss(PullSize::SetUp, false, DryMage()));
}

TEST(DcRestFloorTest, AFedDamageDealerPullsTheChainedBossRoom)
{
    Readiness r = DryMage();
    r.lowestDamageManaPct = kDryChainDamageMana;
    EXPECT_EQ(PullSize::FacePull, HoldDryPartyFromChainedBoss(PullSize::FacePull, true, r));
    // No mana-using damage dealer at all reads 100.
    EXPECT_EQ(PullSize::FacePull,
              HoldDryPartyFromChainedBoss(PullSize::FacePull, true, Readiness{}));
}

TEST(DcRestFloorTest, TheDrinkHoldNeverLoosensAStricterVerdict)
{
    EXPECT_EQ(PullSize::TooBig, HoldDryPartyFromChainedBoss(PullSize::TooBig, true, DryMage()));
    EXPECT_EQ(PullSize::Wait, HoldDryPartyFromChainedBoss(PullSize::Wait, true, DryMage()));
}

// ---- the no-drink damage dealer's wait bound (mod-dungeon-clear#113) ---------------

namespace
{
    Member NoDrinkMage(std::uint32_t waitedMs, bool ordered)
    {
        Member m = Mage();
        m.canDrink = false;
        m.ordered = ordered;
        m.waitedMs = waitedMs;
        return m;
    }
}

TEST(DcRestFloorTest, ANoDrinkDamageDealerHoldsTheGateUntilTheBoundThenStops)
{
    for (bool ordered : {false, true})
    {
        Member m = NoDrinkMage(DC_NO_DRINK_DAMAGE_WAIT_MS - 1, ordered);
        EXPECT_FALSE(NoDrinkWaitBoundReached(m));
        EXPECT_GT(FloorsFor(m, kHp, kMp, Risk::Hard).mp, 0.0f);

        m.waitedMs = DC_NO_DRINK_DAMAGE_WAIT_MS;
        EXPECT_TRUE(NoDrinkWaitBoundReached(m));
        EXPECT_FLOAT_EQ(0.0f, FloorsFor(m, kHp, kMp, Risk::Hard).mp);
        // Health is never waived.
        EXPECT_FLOAT_EQ(kHp, FloorsFor(m, kHp, kMp, Risk::Hard).hp);
    }
}

TEST(DcRestFloorTest, TheNoDrinkBoundIsTwentySeconds)
{
    EXPECT_EQ(20000u, DC_NO_DRINK_DAMAGE_WAIT_MS);
}

TEST(DcRestFloorTest, ANoDrinkHealerOrTankKeepsTodaysBehaviorPastTheBound)
{
    for (bool ordered : {false, true})
    {
        Member h = Priest();
        h.canDrink = false;
        h.ordered = ordered;
        h.waitedMs = 10 * DC_NO_DRINK_DAMAGE_WAIT_MS;
        EXPECT_FALSE(NoDrinkWaitBoundReached(h));
        Member same = h;
        same.waitedMs = 0;
        EXPECT_FLOAT_EQ(FloorsFor(same, kHp, kMp, Risk::Hard).mp, FloorsFor(h, kHp, kMp, Risk::Hard).mp);

        Member t;
        t.role = Role::Tank;
        t.usesMana = true;
        t.canDrink = false;
        t.ordered = ordered;
        t.waitedMs = 10 * DC_NO_DRINK_DAMAGE_WAIT_MS;
        EXPECT_FALSE(NoDrinkWaitBoundReached(t));
        EXPECT_GT(FloorsFor(t, kHp, kMp, Risk::Hard).mp, 0.0f);
    }
}

TEST(DcRestFloorTest, ADamageDealerHoldingADrinkIsWaitedForPastTheBound)
{
    for (bool ordered : {false, true})
    {
        Member m = Mage();
        m.ordered = ordered;
        m.waitedMs = 10 * DC_NO_DRINK_DAMAGE_WAIT_MS;
        EXPECT_FALSE(NoDrinkWaitBoundReached(m));
        EXPECT_FLOAT_EQ(kMp, FloorsFor(m, kHp, kMp, Risk::Hard).mp);
    }
}

TEST(DcRestFloorTest, AMemberWhoDoesNotUseManaIsNeverBoundedByTheDrinkWait)
{
    Member r = Rogue();
    r.canDrink = false;
    r.waitedMs = 10 * DC_NO_DRINK_DAMAGE_WAIT_MS;
    EXPECT_FALSE(NoDrinkWaitBoundReached(r));
}

// The call sites: the pure kernel above is only worth something if the trigger and
// the gate actually consult it.
TEST(DcRestFloorTest, TheNeedsDrinkTriggerAsksForAUsableDrink)
{
    std::string const code = DcSourceScan::StripComments(DcSourceScan::ReadFile(
        DcSourceScan::ModuleSrc() / "Ai/Dungeon/DungeonClear/Trigger/DungeonClearTriggers.cpp"));
    std::size_t const begin = code.find("DungeonClearNeedsDrinkTrigger::IsActive()");
    ASSERT_NE(begin, std::string::npos);
    std::size_t const end = code.find("DungeonClearNeedsEatTrigger::IsActive()", begin);
    ASSERT_NE(end, std::string::npos);
    EXPECT_FALSE(DcSourceScan::CallOffsets(code.substr(begin, end - begin),
                                           "DcPartyState::HasUsableDrink").empty());
}

TEST(DcRestFloorTest, TheRestGateCarriesTheWaitClockAndTheReasonNamesNoDrink)
{
    std::string const code = DcSourceScan::StripComments(DcSourceScan::ReadFile(
        DcSourceScan::ModuleSrc() / "Ai/Dungeon/DungeonClear/Util/DcPartyState.cpp"));
    EXPECT_NE(code.find("gate.waitedMs"), std::string::npos);
    EXPECT_NE(code.find("m.waitedMs = waitedMs"), std::string::npos);
    EXPECT_NE(code.find("\"low mana, no drink\""), std::string::npos);
}

// The planner end of #156: the pure rule above is only worth something if the
// planner feeds it a boss found among the counted mobs and uses its verdict.
TEST(DcRestFloorTest, ThePullPlannerFeedsTheDrinkHoldABossFromTheCountedMobs)
{
    std::string const code = DcSourceScan::StripComments(DcSourceScan::ReadFile(
        DcSourceScan::ModuleSrc() / "Ai/Dungeon/DungeonClear/Util/DcPullPlanner.cpp"));
    std::size_t const flag = code.find("bool bossChained = false;");
    ASSERT_NE(flag, std::string::npos);
    std::size_t const call = code.find("HoldDryPartyFromChainedBoss", flag);
    ASSERT_NE(call, std::string::npos);
    // The flag is set from the counted set, by the dungeon-boss check, before the hold runs.
    std::string const scan = code.substr(flag, call - flag);
    EXPECT_NE(scan.find("for (std::size_t i : counted)"), std::string::npos);
    EXPECT_FALSE(DcSourceScan::CallOffsets(scan, "DcTargeting::IsDungeonBossEntry").empty());
    EXPECT_NE(scan.find("bossChained = true;"), std::string::npos);
    // The hold is given the size verdict, the flag and the readiness, and its result is the size.
    auto const calls = DcSourceScan::CallOffsets(code, "DcRestFloorDecision::HoldDryPartyFromChainedBoss");
    ASSERT_EQ(1u, calls.size());
    auto const args = DcSourceScan::CallArgs(code, calls[0]);
    ASSERT_EQ(3u, args.size());
    EXPECT_EQ("rawSize", args[0]);
    EXPECT_EQ("bossChained", args[1]);
    EXPECT_EQ("ready", args[2]);
    EXPECT_NE(code.find("PullSize const size =", flag), std::string::npos);
}

// The whole decision the planner makes for the Stilgiss room, from the real size
// classifier to the hold: a small pack the party would otherwise face-pull, a mage
// at 12 percent, Fineous in chain range. Without HoldDryPartyFromChainedBoss the
// party pulls; with it the party waits for the drink.
TEST(DcRestFloorTest, TheStilgissRoomWithADryMageWaitsForTheDrinkEndToEnd)
{
    Readiness r = DryMage();
    PullSize const raw = ClassifyPullSize(/*weight*/ 6, /*tag*/ 6, /*ceiling*/ 12, r, kNeverWholePct);
    EXPECT_NE(PullSize::TooBig, raw);

    PullSize const chained = HoldDryPartyFromChainedBoss(raw, /*bossChained*/ true, r);
    EXPECT_EQ(PullSize::Wait, chained);
    EXPECT_TRUE(PullSizeHolds(chained, /*waitExpired*/ false));

    // The same pack with no boss in chain range is left to the classifier.
    EXPECT_EQ(raw, HoldDryPartyFromChainedBoss(raw, /*bossChained*/ false, r));

    // Once the mage has drunk to the damage-mana floor the party pulls the room.
    r.lowestManaPct = kDryChainDamageMana;
    r.lowestDamageManaPct = kDryChainDamageMana;
    PullSize const fed = ClassifyPullSize(6, 6, 12, r, kNeverWholePct);
    EXPECT_EQ(fed, HoldDryPartyFromChainedBoss(fed, /*bossChained*/ true, r));
}

// ---- the size bound of a raid's pull (#214) ------------------------------------
//
// Molten Core, forty: a pack of thirty imps (90 thirds) was pulled whole at a dry
// raid and cost sixteen dead. Set-up pulls up to 33 thirds went well.

namespace
{
    Readiness ReadyRaid() { return Readiness{}; }

    Readiness RaidAtHalfMana()
    {
        Readiness r;
        r.healerManaPct = 50.0f;
        r.lowestManaPct = 50.0f;
        r.lowestDamageManaPct = 50.0f;
        return r;
    }
}

TEST(DcRestFloorTest, ARaidHoldsNinetyThirdsAtHalfManaAndPullsThemOnceReady)
{
    PullSize const dry = BoundRaidPull(PullSize::FacePull, 90, RaidAtHalfMana());
    EXPECT_EQ(PullSize::Wait, dry);
    EXPECT_TRUE(RaidPullSizeHolds(dry));

    PullSize const ready = BoundRaidPull(PullSize::FacePull, 90, ReadyRaid());
    EXPECT_EQ(PullSize::SetUp, ready);  // to a camp, never walked into
    EXPECT_FALSE(RaidPullSizeHolds(ready));
}

// Who drinks between the ordinary floor and the bound's own bar? Everybody who has drunk
// and eaten up to the targets of the hold must pass the bound, or the raid stands with
// nobody sitting down.
TEST(DcRestFloorTest, ARaidThatDrankUpToTheHoldsTargetsIsReadyForTheBigPack)
{
    Readiness r;
    r.healerManaPct = RaidSizeHoldMana(Role::Healer);
    r.lowestDamageManaPct = RaidSizeHoldMana(Role::Damage);
    r.lowestManaPct = r.lowestDamageManaPct;
    r.tankHpPct = RaidSizeHoldHp(Role::Tank);
    EXPECT_EQ(PullSize::SetUp, BoundRaidPull(PullSize::FacePull, 90, r));
    // A healer at 55 is above the ordinary floor and still short of the bound.
    r.healerManaPct = 55.0f;
    EXPECT_EQ(PullSize::Wait, BoundRaidPull(PullSize::FacePull, 90, r));
    EXPECT_LT(r.healerManaPct, RaidSizeHoldMana(Role::Healer));
}

TEST(DcRestFloorTest, ARaidWithOneDeadOrOneFightingIsNotReadyForABigPack)
{
    Readiness down = ReadyRaid();
    down.membersDown = 1;
    EXPECT_EQ(PullSize::Wait, BoundRaidPull(PullSize::SetUp, 90, down));

    Readiness fighting = ReadyRaid();
    fighting.membersFighting = 1;
    EXPECT_EQ(PullSize::Wait, BoundRaidPull(PullSize::SetUp, 90, fighting));
}

TEST(DcRestFloorTest, FortyFiveThirdsAreTheBoundAndSmallerPacksAreLeftAlone)
{
    EXPECT_EQ(PullSize::FacePull, BoundRaidPull(PullSize::FacePull, 45, RaidAtHalfMana()));
    EXPECT_EQ(PullSize::SetUp, BoundRaidPull(PullSize::SetUp, 33, RaidAtHalfMana()));
    EXPECT_EQ(PullSize::Wait, BoundRaidPull(PullSize::FacePull, 46, RaidAtHalfMana()));
}

// ---- the crowd around a raid's leader ------------------------------------------
//
// Molten Core, forty: a lone walker met the leader 26 yards from three packs of ten
// imps. Each pack weighs 30 thirds, under the bound; nineteen imps stood within the
// 50 yards. Fought where it stood, the walker brought all thirty and the raid wiped.
TEST(DcRaidCrowdTest, ThePacksAroundTheLeaderCountTogether)
{
    EXPECT_TRUE(RaidCrowdNear(/*raid*/ true, /*justMet*/ true, 3 * 19));
    EXPECT_TRUE(RaidCrowdNear(true, true, 90));
}

TEST(DcRaidCrowdTest, OnePackUnderTheBoundIsNoCrowd)
{
    EXPECT_FALSE(RaidCrowdNear(true, true, 0));
    EXPECT_FALSE(RaidCrowdNear(true, true, 30));
    EXPECT_FALSE(RaidCrowdNear(true, true, kRaidPackThirds));
    EXPECT_TRUE(RaidCrowdNear(true, true, kRaidPackThirds + 1));
}

TEST(DcRaidCrowdTest, APartyOfFiveIsNotTouched)
{
    EXPECT_FALSE(RaidCrowdNear(/*raid*/ false, true, 90));
}

// The same crowd in the middle of a fight that stands: the raid is not pulled out of it.
TEST(DcRaidCrowdTest, AFightThatRunsIsLeftWhereItStands)
{
    EXPECT_FALSE(RaidCrowdNear(true, /*justMet*/ false, 90));
}
