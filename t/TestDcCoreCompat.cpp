/*
 * DcCoreCompat::MoveKnockbackFrom on both core shapes (#80).
 *
 * The deployed core takes a fifth allowClientControlled argument; the previous
 * (fork) core takes four and skips client-controlled players, with
 * MoveKnockbackFromForPlayer as its unguarded copy. These fakes have exactly
 * those shapes, so the shim is checked for both cores in one build.
 */

#include "gtest/gtest.h"
#include "Ai/Dungeon/DungeonClear/Util/DcCoreCompat.h"

#include <string>

namespace
{
    struct FakeOwner
    {
        bool player = false;
        bool clientControlled = false;
        bool IsPlayer() const { return player; }
        bool IsClientControlled() const { return clientControlled; }
    };

    // Deployed core: one call with an allowClientControlled flag.
    struct FakeNewMotion
    {
        std::string called;
        bool allow = false;
        float xy = 0.0f;
        void MoveKnockbackFrom(float, float, float speedXY, float, bool allowClientControlled = false)
        {
            called = "MoveKnockbackFrom";
            allow = allowClientControlled;
            xy = speedXY;
        }
    };

    // Previous core: four arguments, plus the player-only unguarded variant.
    struct FakeOldMotion
    {
        std::string called;
        float xy = 0.0f;
        void MoveKnockbackFrom(float, float, float speedXY, float)
        {
            called = "MoveKnockbackFrom";
            xy = speedXY;
        }
        void MoveKnockbackFromForPlayer(float, float, float speedXY, float)
        {
            called = "MoveKnockbackFromForPlayer";
            xy = speedXY;
        }
    };

    struct FakeCooldownHistory
    {
        uint32 readySpell = 0;
        bool HasCooldown(uint32 spellId) const { return spellId == readySpell; }
    };

    struct FakePlayerWithSpellHistory
    {
        FakeCooldownHistory const* GetSpellHistory() const { return &history; }
        FakeCooldownHistory history{42};
    };

    struct FakePlayerWithLegacyCooldowns
    {
        bool HasSpellCooldown(uint32 spellId) const { return spellId == 42; }
    };

    struct FakeResettableHistory
    {
        int resets = 0;
        void ResetAllCooldowns() { ++resets; }
    };

    struct FakePlayerWithResettableHistory
    {
        FakeResettableHistory* GetSpellHistory() { return &history; }
        FakeResettableHistory history;
    };

    struct FakePlayerWithLegacyReset
    {
        int removed = 0;
        void RemoveAllSpellCooldown() { ++removed; }
    };
}

TEST(DcCoreCompatKnockback, NewCorePassesAllowClientControlled)
{
    FakeNewMotion motion;
    FakeOwner owner{true, true};
    DcCoreCompat::Detail::MoveKnockbackFrom(motion, &owner, 1.0f, 2.0f, 10.0f, 5.0f);
    EXPECT_EQ(motion.called, "MoveKnockbackFrom");
    EXPECT_TRUE(motion.allow);
    EXPECT_FLOAT_EQ(motion.xy, 10.0f);
}

TEST(DcCoreCompatKnockback, OldCoreClientControlledPlayerUsesForPlayer)
{
    FakeOldMotion motion;
    FakeOwner owner{true, true};
    DcCoreCompat::Detail::MoveKnockbackFrom(motion, &owner, 1.0f, 2.0f, 10.0f, 5.0f);
    EXPECT_EQ(motion.called, "MoveKnockbackFromForPlayer");
    EXPECT_FLOAT_EQ(motion.xy, 10.0f);
}

TEST(DcCoreCompatKnockback, OldCoreCreatureUsesFourArgCall)
{
    FakeOldMotion motion;
    FakeOwner owner{false, false};
    DcCoreCompat::Detail::MoveKnockbackFrom(motion, &owner, 1.0f, 2.0f, 10.0f, 5.0f);
    EXPECT_EQ(motion.called, "MoveKnockbackFrom");
}

TEST(DcCoreCompatKnockback, OldCoreServerControlledPlayerUsesFourArgCall)
{
    FakeOldMotion motion;
    FakeOwner owner{true, false};
    DcCoreCompat::Detail::MoveKnockbackFrom(motion, &owner, 1.0f, 2.0f, 10.0f, 5.0f);
    EXPECT_EQ(motion.called, "MoveKnockbackFrom");
}

TEST(DcCoreCompatKnockback, NullUnitIsANoOp)
{
    DcCoreCompat::MoveKnockbackFrom(nullptr, 1.0f, 2.0f, 10.0f, 5.0f);
    SUCCEED();
}

TEST(DcCoreCompatCooldown, UsesSpellHistoryWhenAvailable)
{
    FakePlayerWithSpellHistory player;
    EXPECT_TRUE(DcCoreCompat::HasSpellCooldown(&player, 42));
    EXPECT_FALSE(DcCoreCompat::HasSpellCooldown(&player, 7));
}

TEST(DcCoreCompatCooldown, FallsBackToLegacyPlayerMethod)
{
    FakePlayerWithLegacyCooldowns player;
    EXPECT_TRUE(DcCoreCompat::HasSpellCooldown(&player, 42));
    EXPECT_FALSE(DcCoreCompat::HasSpellCooldown(&player, 7));
}

TEST(DcCoreCompatCooldown, ResetsEveryCooldownThroughSpellHistory)
{
    FakePlayerWithResettableHistory player;
    DcCoreCompat::RemoveAllSpellCooldowns(&player);
    EXPECT_EQ(player.history.resets, 1);
}

TEST(DcCoreCompatCooldown, ResetFallsBackToLegacyPlayerMethod)
{
    FakePlayerWithLegacyReset player;
    DcCoreCompat::RemoveAllSpellCooldowns(&player);
    EXPECT_EQ(player.removed, 1);
    DcCoreCompat::RemoveAllSpellCooldowns(static_cast<FakePlayerWithLegacyReset*>(nullptr));
    EXPECT_EQ(player.removed, 1);
}

namespace
{
    // The newer core: the creature that sent the list, and the entry of the list.
    struct FakeNewVendorSession
    {
        int vendor = -1;
        uint32 entry = 99;
        void SetCurrentVendor(int guid, uint32 vendorEntry) { vendor = guid; entry = vendorEntry; }
    };

    // The deployed core: the entry alone.
    struct FakeOldVendorSession
    {
        uint32 entry = 99;
        void SetCurrentVendor(uint32 vendorEntry) { entry = vendorEntry; }
    };
}

TEST(DcCoreCompatVendor, AVendorsListIsOpenedAndClosedOnBothCores)
{
    FakeNewVendorSession fresh;
    DcCoreCompat::SetCurrentVendor(&fresh, 7, 9499);
    EXPECT_EQ(fresh.vendor, 7);
    EXPECT_EQ(fresh.entry, 9499u);
    DcCoreCompat::SetCurrentVendor(&fresh, 0, 0);
    EXPECT_EQ(fresh.vendor, 0);
    EXPECT_EQ(fresh.entry, 0u);

    FakeOldVendorSession old;
    DcCoreCompat::SetCurrentVendor(&old, 7, 9499);
    EXPECT_EQ(old.entry, 9499u);
    DcCoreCompat::SetCurrentVendor(&old, 0, 0);
    EXPECT_EQ(old.entry, 0u);

    DcCoreCompat::SetCurrentVendor(static_cast<FakeOldVendorSession*>(nullptr), 7, 9499);
}
