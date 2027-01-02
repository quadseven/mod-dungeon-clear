/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCCAMPLEASHDECISION_H
#define _PLAYERBOT_DCCAMPLEASHDECISION_H

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

#include "Ai/Dungeon/DungeonClear/Util/DcRestFloorDecision.h"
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
//     of this fight. For one tick only, the tank would go to and fro. Health is
//     compared enemy by enemy: a follower's death takes its attackers off the party
//     for a moment, and that is no blow struck. An enemy that is still walking up to
//     the camp counts as progress: it is slow, not out of reach.
//   * A FOLLOWER IN TROUBLE. The followers are free. An enemy that beats one of them
//     where the tank cannot reach it from the camp lets the tank go for as long as it
//     does, and for good once that has happened too often.
//   * TO AND FRO. A tank that is called home again and again hits nobody and holds
//     nobody. Back at the camp it is given an enemy that is there; when it strays all
//     the same, too often, the leash falls.
//   * TIME. However the fight goes, the leash has an end.
//
//   * NOBODY LEFT. With no healer alive, or no party, there is nothing to stand for.
//
// It binds only a tank that ARRIVED at this camp in this pull: the phase can outlive
// the fight, and a tank that has walked on must not be hauled back over the hall.
//
// The camp is the pull's own, or, when the enemy will not be dragged and the tank goes
// to it instead, the place where that enemy stands. That fight chases on as readily as
// any other, among the same packs. There the tank is on its way when the leash is
// armed, so it binds from the moment the tank is there.
//
// A party's followers are not held by this, and must not be: it is a switch of its own,
// not DcPullContext::AnchoredCampFight.
//
// A RAID takes the leash where a crowd that nobody pulled stands around its camp, on any
// map. Released there, forty run after one enemy that got away, past everything that
// sleeps. So there it holds the members too, for as long as it holds the tank
// (DcPullContext::HoldsRaidAtCamp), and a beaten member does not let the tank go: the
// raid has other tanks, and the head that leaves draws the others along.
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
    // A raid's: with forty in a fight one step of the world can take seconds, and the
    // fight is longer.
    inline constexpr uint32 RAID_GAP_MS = 15000;
    inline constexpr uint32 RAID_MAX_MS = 300000;
    inline constexpr uint32 RAID_MAX_RECALLS = 20;
    // How far past the leash a tank standing on its edge still hits.
    inline constexpr float REACH = 5.0f;
    // An enemy out of reach came this much closer to the camp than ever before: it is
    // coming.
    inline constexpr float CLOSING_STEP = 1.0f;
    // An enemy this close to its victim is beating it, not casting at it.
    inline constexpr float BEATING_RANGE = 8.0f;
    // After this many separate rescues the fight has moved: let it be where it is.
    inline constexpr uint32 MAX_RESCUES = 3;
    // Walks home in one fight. At its worst, out and back takes little more than a
    // second, so this is about as long as STALL_MS.
    inline constexpr uint32 MAX_RECALLS = 8;

    struct Foe
    {
        uint64 id = 0;
        float  hpPct = 0.0f;      // 0 = dead
        float  toCamp = 0.0f;     // yards; in State the closest it has been
        bool   attacks = false;   // in combat with the party or a pet on this tick
    };

    struct State
    {
        bool   armed = false;
        bool   arrived = false;  // the tank has been inside the leash since it was armed
        bool   raid = false;     // a raid's: it holds the members as well
        bool   rescuing = false;
        uint32 rescues = 0;
        uint32 recalls = 0;
        uint32 armedMs = 0;
        uint32 tickMs = 0;
        uint32 progressMs = 0;
        std::vector<Foe> foes;      // everyone who has fought us here, as last seen
    };

    struct Inputs
    {
        uint32 nowMs = 0;
        // Whoever is in combat with the party or its pets, and everyone of State::foes who can
        // still be found, attacking or not, dead or alive. Each once.
        std::vector<Foe> foes;
        float  tankToCamp = 0.0f;
        bool   alone = false;           // no healer alive, or nobody but the tank
        bool   followerBeaten = false;  // BeatsOutOfReach is true for one of them
    };

    enum class Verdict
    {
        Off,          // no leash: never armed, or fallen earlier
        Hold,         // the leash applies this tick
        Yield,        // it does not apply this tick, and stays armed
        FellStalled,  // it fell on this tick, for the rest of the fight
        FellRescues,
        FellRecalls,
        FellTime,
        FellGap,
        FellAlone,
    };

    // Does a camp fight take the leash? A party on the maps whose halls hold a second pack
    // within reach, a raid by the crowd around its camp, in thirds of an elite.
    inline bool Applies(bool raid, bool sweepMap, unsigned crowdThirds)
    {
        return raid ? crowdThirds > DcRestFloorDecision::kRaidPackThirds : sweepMap;
    }

    // Called when the party is released: `arrived` when the tank stands on its camp with
    // the pack, not yet when it turns round to go to an enemy that will not be dragged.
    inline State Arm(uint32 nowMs, bool arrived, bool raid = false)
    {
        State s;
        s.armed = true;
        s.arrived = arrived;
        s.raid = raid;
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
    inline Verdict Step(State& s, Inputs const& in, float leash)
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
        if (sinceTick > (s.raid ? RAID_GAP_MS : GAP_MS))
            return fall(Verdict::FellGap);
        if (in.nowMs - s.armedMs > (s.raid ? RAID_MAX_MS : MAX_MS))
            return fall(Verdict::FellTime);
        if (in.alone)
            return fall(Verdict::FellAlone);

        // Only an enemy seen before can show progress: a joiner, or one that comes back
        // to the list, is a new mark to measure from.
        bool anyAttacks = false;
        std::vector<Foe> seen;
        seen.reserve(in.foes.size());
        for (Foe foe : in.foes)
        {
            anyAttacks = anyAttacks || foe.attacks;
            auto const old = std::find_if(s.foes.begin(), s.foes.end(),
                                          [&foe](Foe const& f) { return f.id == foe.id; });
            if (old != s.foes.end())
            {
                bool const closing =
                    foe.toCamp > leash + REACH && foe.toCamp < old->toCamp - CLOSING_STEP;
                if (foe.hpPct < old->hpPct - 0.01f || closing)
                    s.progressMs = in.nowMs;
                // The mark moves only with a step that counts, so that the small steps
                // of a slow walker add up.
                if (!closing)
                    foe.toCamp = old->toCamp;
            }
            if (foe.hpPct > 0.0f)
                seen.push_back(foe);
        }
        s.foes = std::move(seen);
        if (in.nowMs - s.progressMs > STALL_MS)
            return fall(Verdict::FellStalled);

        s.arrived = s.arrived || in.tankToCamp <= leash;
        if (!s.arrived)
            return Verdict::Yield;

        if (in.followerBeaten && !s.raid)
        {
            if (!s.rescuing && ++s.rescues > MAX_RESCUES)
                return fall(Verdict::FellRescues);
            s.rescuing = true;
            return Verdict::Yield;
        }
        s.rescuing = false;

        // Nobody fights us: there is nothing to hold a tank for.
        return anyAttacks ? Verdict::Hold : Verdict::Yield;
    }

    // The tank strayed and is about to be called home. False: it has been too often, and
    // the leash falls instead.
    inline bool MayRecall(State& s)
    {
        if (++s.recalls <= (s.raid ? RAID_MAX_RECALLS : MAX_RECALLS))
            return true;
        s = State{};
        return false;
    }

    // Home again: the enemy to turn to, the nearest to the camp that a tank inside the
    // leash can hit. 0 = none is there.
    inline uint64 FoeAtHome(Inputs const& in, float leash)
    {
        Foe const* best = nullptr;
        for (Foe const& foe : in.foes)
            if (foe.attacks && foe.hpPct > 0.0f && foe.toCamp <= leash + REACH &&
                (!best || foe.toCamp < best->toCamp))
                best = &foe;
        return best ? best->id : 0;
    }

    inline char const* Why(Verdict v)
    {
        switch (v)
        {
            case Verdict::FellStalled: return "the enemies lost no health for too long";
            case Verdict::FellRescues: return "followers were beaten out of reach too often";
            case Verdict::FellRecalls: return "the tank was called home too often";
            case Verdict::FellTime:    return "the fight outlasted it";
            case Verdict::FellAlone:   return "no healer or no party is left";
            case Verdict::FellGap:     return "the tank was out of the fight in between";
            default:                   return "";
        }
    }
}

#endif
