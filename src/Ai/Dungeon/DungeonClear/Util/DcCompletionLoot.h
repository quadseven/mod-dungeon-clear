#ifndef _PLAYERBOT_DC_COMPLETION_LOOT_H
#define _PLAYERBOT_DC_COMPLETION_LOOT_H

#include <cstdint>

namespace DcCompletionLoot
{
    // One catalogue for both the ordinary loot filter and terminal pickup.
    constexpr std::uint32_t KeyForChest(std::uint32_t chest)
    {
        return chest == 103821 ? 7146 : chest == 179516 ? 18266 : 0;
    }

    // Every door key the run earns by looting: the two chest keys above and the
    // Crescent Key (18249) from Pusillin's corpse in Dire Maul East. A key the
    // bot lacks is worth a corpse stop whatever DungeonClear.LootMinQuality says.
    constexpr bool IsDoorKey(std::uint32_t item)
    {
        return item == 7146 || item == 18266 || item == 18249;
    }

    // Bag family mask of the keyring (the core's BAG_FAMILY_MASK_KEYS).
    constexpr std::uint32_t BAG_FAMILY_KEYS = 0x100;

    // Do full bags rule this item out of a corpse stop? playerbots "bag space"
    // counts the bags and never the keyring, so 100 percent full says nothing
    // about an item that goes to the keyring (the Crescent Key and every other
    // key). wow-overseer#812: a member with full bags skipped Pusillin's corpse
    // and was the one member of the run left without the Crescent Key. The
    // core's own store check still refuses an item there is no room for.
    constexpr bool FullBagsRefuse(bool bagsFull, std::uint32_t bagFamily)
    {
        return bagsFull && (bagFamily & BAG_FAMILY_KEYS) == 0;
    }

    // Does opening this corpse start a group roll on this item? The core rolls
    // for the pieces at or above the party's threshold when the corpse is
    // opened for the first time, and at no other moment. Whoever opens it needs
    // no room: the roll picks the winner. #201: a party with full
    // bags passed by every boss without gold, and nobody rolled for his piece.
    // An opened corpse is over for a member without room, also when a piece it
    // won and could not store still lies there under its name.
    constexpr bool OpeningStartsARoll(bool corpseOpened, bool partyRolls, bool underThreshold)
    {
        return !corpseOpened && partyRolls && !underThreshold;
    }

    constexpr float MAX_APPROACH_YARDS = 40.0f;
    constexpr std::uint32_t BUDGET_MS = 15000;

    struct Inputs
    {
        bool mayAct = true;
        bool started = false;
        bool needsKey = false;
        bool chestPresent = false;
        bool busy = false;
        bool walking = false;
        float yards = 0.0f;
        float lootRadius = 0.0f;
        std::uint32_t elapsedMs = 0;
    };

    enum class Step { Finish, Wait, Approach, Loot, TimedOut };

    constexpr Step Decide(Inputs const& in)
    {
        if (!in.mayAct)
            return Step::Wait;
        if (!in.needsKey)
            return Step::Finish;
        if (in.started && in.elapsedMs >= BUDGET_MS)
            return Step::TimedOut;
        // A consumable chest briefly despawns between ordinary pickups.
        if (!in.chestPresent)
            return in.started ? Step::Wait : Step::Finish;
        if (!(in.yards >= 0.0f && in.yards <= MAX_APPROACH_YARDS) ||
            !(in.lootRadius > 1.0f))
            return Step::Finish;
        if (in.busy || in.walking)
            return Step::Wait;
        return in.yards > in.lootRadius - 1.0f ? Step::Approach : Step::Loot;
    }
}

#endif
