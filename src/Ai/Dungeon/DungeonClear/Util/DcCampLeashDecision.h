/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCCAMPLEASHDECISION_H
#define _PLAYERBOT_DCCAMPLEASHDECISION_H

#include <cstdint>

#include "Define.h"

// PURE kernel for the TANK'S CAMP LEASH in an ORDINARY camp fight: a trash pull with
// no script and no room box, in a small party, on a map whose halls hold more than
// one pack within reach of each other.
//
// The pull itself is right there: the pack is tagged, dragged home, and the party is
// released at the camp. Then the fight belongs to stock combat, which chases. In
// Scholomance some of what was pulled walks at half speed and some of it casts from
// where it stands, so the chase leads the tank back down the hall it came from, into
// packs nobody has pulled. Most of the enemies that joined late did so with the tank
// far off its camp.
//
// So the tank keeps the leash a scripted stage already has. What an ordinary fight
// does NOT have is a scripted stage's ways out, so they are here:
//   * PROGRESS. An enemy that keeps its distance can neither come nor be reached.
//     When the enemies have lost no health for a while, the leash falls for the REST
//     of this fight. For one tick only, the tank would go to and fro. An enemy that is
//     still walking up to the camp counts as progress: it is slow, not out of reach.
//   * A FOLLOWER IN TROUBLE. The followers are free. An enemy that beats one of them
//     where the tank cannot reach it from the camp lets the tank go for as long as it
//     does, and for good once that has happened too often.
//   * TIME. However the fight goes, the leash has an end.
//
// It binds only a tank that ARRIVED at this camp in this pull: the phase can outlive
// the fight, and a tank that has walked on must not be hauled back over the hall.
//
// Followers are not held by this, and must not be: it is a switch of its own, not
// DcPullContext::AnchoredCampFight.
namespace DcCampLeash
{
    // No health lost for this long: the fight has stopped happening. The same span a
    // scripted stage waits before it moves its camp at a standoff.
    inline constexpr uint32 STALL_MS = 8000;
    // The leash's life, counted from the arrival at camp and never restarted.
    inline constexpr uint32 MAX_MS = 120000;
    // No tick of the maneuver for this long: the tank was out of combat in between, so
    // whatever it fights now is another fight.
    inline constexpr uint32 GAP_MS = 5000;
    // How far past the leash a tank standing on its edge still hits.
    inline constexpr float REACH = 5.0f;
    // The nearest enemy came this much closer to the camp than ever before: it is coming.
    inline constexpr float CLOSING_STEP = 1.0f;
    // An enemy this close to its victim is beating it, not casting at it.
    inline constexpr float BEATING_RANGE = 8.0f;
    // After this many separate rescues the fight has moved: let it be where it is.
    inline constexpr uint32 MAX_RESCUES = 3;

    struct State
    {
        bool   armed = false;
        bool   rescuing = false;
        uint32 rescues = 0;
        uint32 armedMs = 0;
        uint32 tickMs = 0;
        uint32 progressMs = 0;
        float  hpSum = 0.0f;
        float  nearestBest = 0.0f;  // since the last health lost; 0 = not measured yet
    };

    struct Inputs
    {
        uint32 nowMs = 0;
        bool   anyEnemy = false;        // somebody living attacks the party or its pets
        float  hpSum = 0.0f;            // their summed health percent, each counted once
        float  nearest = 0.0f;          // the nearest of them, in yards from the camp
        bool   followerBeaten = false;  // BeatsOutOfReach is true for one of them
    };

    enum class Verdict
    {
        Off,          // no leash: never armed, or fallen earlier
        Hold,         // the leash applies this tick
        Yield,        // it does not apply this tick, and stays armed
        FellStalled,  // it fell on this tick, for the rest of the fight
        FellRescues,
        FellTime,
        FellGap,
    };

    // Called when the tank stands on its camp with the pack and the party is released.
    inline State Arm(uint32 nowMs)
    {
        State s;
        s.armed = true;
        s.armedMs = nowMs;
        s.tickMs = nowMs;
        s.progressMs = nowMs;
        return s;
    }

    // Is this enemy beating a follower where a tank inside the leash cannot help?
    inline bool BeatsOutOfReach(float enemyToCamp, float enemyToVictim, float leash)
    {
        return enemyToCamp > leash + REACH && enemyToVictim <= BEATING_RANGE;
    }

    // Unsigned subtraction throughout, so the clock may wrap.
    inline Verdict Step(State& s, Inputs const& in)
    {
        if (!s.armed)
            return Verdict::Off;

        auto fall = [&s](Verdict v)
        {
            s = State{};
            return v;
        };

        uint32 const sinceTick = in.nowMs - s.tickMs;
        s.tickMs = in.nowMs;
        if (sinceTick > GAP_MS)
            return fall(Verdict::FellGap);
        if (in.nowMs - s.armedMs > MAX_MS)
            return fall(Verdict::FellTime);

        // Only health LOST is progress. An enemy that joins raises the sum; that is a
        // new mark to measure from, not a sign that anyone is being hit.
        if (in.hpSum < s.hpSum - 0.01f)
        {
            s.progressMs = in.nowMs;
            s.nearestBest = 0.0f;
        }
        s.hpSum = in.hpSum;
        if (in.anyEnemy && s.nearestBest <= 0.0f)
            s.nearestBest = in.nearest;
        else if (in.anyEnemy && in.nearest < s.nearestBest - CLOSING_STEP)
        {
            s.progressMs = in.nowMs;
            s.nearestBest = in.nearest;
        }
        if (in.nowMs - s.progressMs > STALL_MS)
            return fall(Verdict::FellStalled);

        if (in.followerBeaten)
        {
            if (!s.rescuing && ++s.rescues > MAX_RESCUES)
                return fall(Verdict::FellRescues);
            s.rescuing = true;
            return Verdict::Yield;
        }
        s.rescuing = false;

        // Nobody fights us: there is nothing to hold a tank for.
        return in.anyEnemy ? Verdict::Hold : Verdict::Yield;
    }

    inline char const* Why(Verdict v)
    {
        switch (v)
        {
            case Verdict::FellStalled: return "the enemies lost no health for too long";
            case Verdict::FellRescues: return "followers were beaten out of reach too often";
            case Verdict::FellTime:    return "the fight outlasted it";
            case Verdict::FellGap:     return "the tank was out of the fight in between";
            default:                   return "";
        }
    }
}

#endif
