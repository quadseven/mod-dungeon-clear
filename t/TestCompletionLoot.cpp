#include "gtest/gtest.h"
#include "DcCompletionLoot.h"
#include <limits>

namespace
{
    DcCompletionLoot::Inputs MissingKey()
    {
        DcCompletionLoot::Inputs in;
        in.started = true;
        in.needsKey = true;
        in.chestPresent = true;
        in.yards = 30.0f;
        in.lootRadius = 15.0f;
        return in;
    }
}

TEST(DcCompletionLoot, ApproachesTheOutOfRadiusStrongboxThenYieldsToOrdinaryLoot)
{
    auto in = MissingKey();
    EXPECT_EQ(DcCompletionLoot::Decide(in), DcCompletionLoot::Step::Approach);
    in.walking = true;
    EXPECT_EQ(DcCompletionLoot::Decide(in), DcCompletionLoot::Step::Wait);
    in.walking = false;
    in.yards = 14.0f;
    EXPECT_EQ(DcCompletionLoot::Decide(in), DcCompletionLoot::Step::Loot);
    in.needsKey = false;
    EXPECT_EQ(DcCompletionLoot::Decide(in), DcCompletionLoot::Step::Finish);
}

TEST(DcCompletionLoot, PreservesCombatAndFinalBossLootBeforeApproaching)
{
    auto in = MissingKey();
    in.mayAct = false;
    EXPECT_EQ(DcCompletionLoot::Decide(in), DcCompletionLoot::Step::Wait);
    in.mayAct = true;
    in.busy = true;
    EXPECT_EQ(DcCompletionLoot::Decide(in), DcCompletionLoot::Step::Wait);
}

TEST(DcCompletionLoot, ADespawningChestCannotKeepTheDriveForever)
{
    auto in = MissingKey();
    in.chestPresent = false;
    EXPECT_EQ(DcCompletionLoot::Decide(in), DcCompletionLoot::Step::Wait);
    in.elapsedMs = DcCompletionLoot::BUDGET_MS;
    EXPECT_EQ(DcCompletionLoot::Decide(in), DcCompletionLoot::Step::TimedOut);
    in.started = false;
    EXPECT_EQ(DcCompletionLoot::Decide(in), DcCompletionLoot::Step::Finish);
}

TEST(DcCompletionLoot, RefusesDistantAndInvalidMovement)
{
    auto in = MissingKey();
    for (float yards : {41.0f, -1.0f, std::numeric_limits<float>::quiet_NaN()})
    {
        in.yards = yards;
        EXPECT_EQ(DcCompletionLoot::Decide(in), DcCompletionLoot::Step::Finish);
    }
    in.yards = 30.0f;
    in.lootRadius = 0.0f;
    EXPECT_EQ(DcCompletionLoot::Decide(in), DcCompletionLoot::Step::Finish);
}

TEST(DcCompletionLoot, UsesTheOrdinaryLootKeyCatalogue)
{
    EXPECT_EQ(DcCompletionLoot::KeyForChest(103821), 7146u);
    EXPECT_EQ(DcCompletionLoot::KeyForChest(179516), 18266u);
    EXPECT_EQ(DcCompletionLoot::KeyForChest(12345), 0u);
}

// The corpse loot filter keeps a door key worth a stop whatever the quality
// floor: both chest keys and the Crescent Key from Pusillin's corpse.
TEST(DcCompletionLoot, DoorKeyCatalogueCoversTheCrescentKey)
{
    EXPECT_TRUE(DcCompletionLoot::IsDoorKey(18249));  // Crescent Key
    EXPECT_TRUE(DcCompletionLoot::IsDoorKey(DcCompletionLoot::KeyForChest(103821)));
    EXPECT_TRUE(DcCompletionLoot::IsDoorKey(DcCompletionLoot::KeyForChest(179516)));
    EXPECT_FALSE(DcCompletionLoot::IsDoorKey(0));
    EXPECT_FALSE(DcCompletionLoot::IsDoorKey(12345));
}

// AI-REVIEW 2026-10-31 [poolside/laguna-s-2.1] L1 (PR #92):
// An already-owned key must finish before any approach, not only after looting.
TEST(DcCompletionLoot, AlreadyOwnedKeyNeverStartsAnApproach)
{
    auto in = MissingKey();
    in.started = false;
    in.needsKey = false;
    EXPECT_EQ(DcCompletionLoot::Decide(in), DcCompletionLoot::Step::Finish);
}

// wow-overseer#812: "bag space" counts the bags, never the keyring. A member
// whose bags read full skipped Pusillin's corpse and was left without the
// Crescent Key (bag family 0x100). Full bags still rule out a bag item.
TEST(DcCompletionLoot, FullBagsDoNotRuleOutAKeyringItem)
{
    EXPECT_FALSE(DcCompletionLoot::FullBagsRefuse(true, 0x100));   // Crescent Key
    EXPECT_FALSE(DcCompletionLoot::FullBagsRefuse(true, 0x100 | 0x1));
    EXPECT_TRUE(DcCompletionLoot::FullBagsRefuse(true, 0));         // Runecloth
    EXPECT_FALSE(DcCompletionLoot::FullBagsRefuse(false, 0));
    EXPECT_FALSE(DcCompletionLoot::FullBagsRefuse(false, 0x100));
}

// #201: a group roll starts when a corpse is opened for the first
// time and at no other moment. A party whose bags were all full walked past a
// boss that carries no gold, and his rare piece was never rolled for.
TEST(DcCompletionLoot, FullBagsStillOpenACorpseThatStartsARoll)
{
    EXPECT_TRUE(DcCompletionLoot::OpeningStartsARoll(false, true, false));
}

// Once open, the corpse has nothing for a member without room: a won piece it
// could not store lies there under its own name, and must not call it back.
TEST(DcCompletionLoot, FullBagsDoNotReturnToAnOpenedCorpse)
{
    EXPECT_FALSE(DcCompletionLoot::OpeningStartsARoll(true, true, false));
    EXPECT_FALSE(DcCompletionLoot::OpeningStartsARoll(false, false, false));  // no rolls: master loot, no party
    EXPECT_FALSE(DcCompletionLoot::OpeningStartsARoll(false, true, true));    // below the roll threshold
}
