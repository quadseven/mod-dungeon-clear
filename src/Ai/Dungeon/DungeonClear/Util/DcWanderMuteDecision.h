/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCWANDERMUTEDECISION_H
#define _PLAYERBOT_DCWANDERMUTEDECISION_H

#include <string>

// PURE kernel for the wander mute: which stock actions walk a bot away on its own,
// and for whom they are refused.
//
// The mute used to hang on the bot's own `enabled` flag, which only the leader
// carries. An active run hides that: follow-tank outranks the wander strategies. A
// PAUSED run does not. The party tank reads null, follow-tank stands down, and a
// follower that carries `new rpg` picks a friendly NPC and walks to it, through the
// instance, while the party rests. It then never comes back in range, and the run
// stops on the party-ready timeout.
namespace DcWanderMute
{
    // The run a bot is in, as its owner (DcLeaderSignal::FindRunOwner) carries it.
    enum class Run
    {
        Off,
        Active,
        Paused
    };

    inline Run RunOf(bool enabled, bool paused)
    {
        return !enabled ? Run::Off : paused ? Run::Paused : Run::Active;
    }

    // Wander-style autonomous navigation (grind / rpg / travel).
    inline bool IsWander(std::string const& name)
    {
        return name.find("grind") != std::string::npos || name.find("rpg") != std::string::npos ||
               name == "travel" || name.find("travel ") != std::string::npos;
    }

    // Proactive engagement: the bot's OWN target-picking that walks it to a mob and
    // pulls.
    inline bool IsProactiveEngage(std::string const& name)
    {
        return name == "attack anything" || name == "move random" || name == "pull action" ||
               name == "pull start" || name == "reach pull";
    }

    // Leader and follower alike, active or paused: neither walks off nor pulls on its
    // own while the run lasts. Food, drink, loot, follow and reactive combat are never
    // muted here.
    inline bool Mutes(std::string const& name, Run run)
    {
        return run != Run::Off && (IsWander(name) || IsProactiveEngage(name));
    }
}  // namespace DcWanderMute

#endif
