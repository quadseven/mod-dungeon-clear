/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCFORMATION_H
#define _PLAYERBOT_DCFORMATION_H

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

#include "Define.h"
#include "DcRestFloorDecision.h"

// Shared formation geometry for parking a party/raid around an anchor (camp
// fan, follow fan, post-drop scatter). Pure arithmetic, header-only, kernel
// tested.
//
// The 5-man fans hardcoded a 1-2yd circle, which is exactly right for 4
// followers and a mosh pit for 39: the circumference must GROW with the
// population or everyone stacks. The primitives here keep the fan deterministic
// per bot (seeded by GUID counter — MoveTo dedups an unchanging destination, so
// each bot glides to one spot and parks) while sizing the ring from how many
// bodies actually stand on it, and optionally splitting roles onto concentric
// rings (melee in, ranged next, healers out) so a raid camp reads as a
// formation instead of a blob.
namespace DcFormation
{
    // Arc length each member needs on its ring. ~2.5yd keeps neighbors outside
    // the stock anti-stack shuffle's contact distance without spreading a small
    // party wider than the old fixed fan.
    inline constexpr float kSlotSpacingYd = 2.5f;

    // Radial gap between consecutive role rings.
    inline constexpr float kRingGapYd = 3.0f;

    // The golden angle (radians): consecutive seeds land maximally apart, so
    // any subset of bots fans evenly without coordination.
    inline constexpr float kGoldenAngle = 2.39996323f;

    // Radius of one ring holding `count` members at kSlotSpacingYd spacing,
    // never below `baseRadius` (the small-party floor — 5-man fans keep their
    // familiar tight circle through it).
    inline float RingRadius(uint32 count, float baseRadius)
    {
        float const need =
            static_cast<float>(count) * kSlotSpacingYd / (2.0f * 3.14159265f);
        return std::max(baseRadius, need);
    }

    // The three concentric role rings for the given role census. Melee hug the
    // anchor; ranged ring opens outside the melee ring; healers outside that.
    // Each ring is sized for ITS population, then pushed outside its inner
    // neighbor by kRingGapYd.
    struct RoleRings
    {
        float melee;
        float ranged;
        float healer;
    };

    inline RoleRings ComputeRoleRings(uint32 meleeCount, uint32 rangedCount,
                                      uint32 healerCount, float baseRadius = 1.5f)
    {
        RoleRings r{};
        r.melee  = RingRadius(meleeCount, baseRadius);
        r.ranged = std::max(RingRadius(rangedCount, baseRadius), r.melee + kRingGapYd);
        r.healer = std::max(RingRadius(healerCount, baseRadius), r.ranged + kRingGapYd);
        return r;
    }

    // A hostile that is not fighting yet: its place, its weight in thirds of an elite,
    // and whether it stands there or walks a patrol.
    struct CrowdSpot
    {
        float x;
        float y;
        float z;
        uint32 thirds;
        bool stands;
    };

    // How far a raid's member stays from a crowd that nobody pulled. An enemy of the
    // raid's own level notices at 20 yards, a few levels above it a little earlier.
    inline constexpr float kRaidClearOfCrowdYd = 25.0f;
    // The widest ring beside a crowd. Forty stand close on it, as a raid of people does.
    inline constexpr float kRaidTightRingYd = 4.0f;
    // The ring is drawn in further where that would still be in the crowd's sight: an
    // enemy two levels above the raid notices at 22 yards. A camp slot lies up to a yard
    // outside its ring, a follower a yard and a half (his own reach), and his ring may be
    // half a yard old (FollowRingIsOld).
    inline constexpr float kRaidOutOfSightYd = 23.5f;
    inline constexpr float kRaidLeastRingYd = 1.0f;

    // A raid's ring beside a crowd. The leader's place is chosen clear of the packs, but
    // forty members stand on a ring 16 yards wide around it, so the ring itself reached
    // into the sight of a crowd the leader had passed at 28 yards. What stands around the
    // place counts all packs together, as RaidCrowdNear does; a crowd over the raid's
    // bound that the ring would come near draws the ring in. The ring is drawn in and not
    // turned away: a follow slot keeps its angle to the leader's facing, so a slot on the
    // far side comes round when he turns. Walkers do not count: a patrol going by would
    // move the whole raid in and out while it drinks.
    inline float RingBesideCrowd(std::vector<CrowdSpot> const& idle, float x, float y, float z,
                                 float ring)
    {
        uint32 thirds = 0;
        float nearest = DcRestFloorDecision::kRaidCrowdYards + ring;
        for (CrowdSpot const& s : idle)
        {
            float const flat = std::hypot(s.x - x, s.y - y);
            if (!s.stands || flat > DcRestFloorDecision::kRaidCrowdYards + ring ||
                std::abs(s.z - z) > DcRestFloorDecision::kRaidCrowdHeight)
                continue;
            thirds += s.thirds;
            nearest = std::min(nearest, flat);
        }
        if (thirds <= DcRestFloorDecision::kRaidPackThirds || nearest - ring >= kRaidClearOfCrowdYd)
            return ring;
        float const clear = nearest - kRaidOutOfSightYd - 1.0f;
        return std::min(ring, std::clamp(clear, kRaidLeastRingYd, kRaidTightRingYd));
    }

    // Whether a running follow is ordered anew: it keeps the distance it was ordered with.
    // A ring drawn in is followed at once, for a crowd is near. Wider again takes two
    // yards: one member who joins or leaves is no new ring.
    inline bool FollowRingIsOld(float ordered, float now)
    {
        return now < ordered - 0.5f || now > ordered + 2.0f;
    }

    // How far a raid's camp stays from a pack that is not pulled: the tight ring, the yard
    // of a slot, and out of sight. The plain setting is measured for five.
    inline float CampClearOf(bool raid, float setting)
    {
        return raid ? std::max(setting, kRaidOutOfSightYd + 1.0f + kRaidTightRingYd) : setting;
    }

    // Whether an enemy stands on the floor of a camp. In a raid the height is taken from
    // the camp itself and a slope is no floor: a pack in a hollow left out thirty imps ten
    // yards above it, and the camp for it lay 26 yards from them.
    inline bool OnCampFloor(bool raid, float enemyZ, float targetZ, float campZ, float level)
    {
        return raid ? std::abs(enemyZ - campZ) <= DcRestFloorDecision::kRaidCrowdHeight
                    : std::abs(enemyZ - targetZ) <= level;
    }

    // Which place on the way back serves when none is clear enough: the farthest. In a raid
    // the clearest among those far enough back, for the farthest may lie beside the next pack.
    inline bool BetterLastCamp(bool raid, float along, float clear, float bestAlong,
                               float bestClear, float farEnough)
    {
        if (!raid || bestAlong < farEnough || along < farEnough || clear == bestClear)
            return along > bestAlong;
        return clear > bestClear;
    }

    // How far a place lies from the nearest enemy that is not fighting, as the camp search
    // measures it: in the plane, those on the camp's floor only.
    inline float ClearOfCrowd(std::vector<CrowdSpot> const& idle, float x, float y, float z)
    {
        float nearest = std::numeric_limits<float>::max();
        for (CrowdSpot const& s : idle)
            if (OnCampFloor(true, s.z, 0.0f, z, 0.0f))
                nearest = std::min(nearest, std::hypot(s.x - x, s.y - y));
        return nearest;
    }

    // Whether the head may fight where the pack caught up with it, short of the camp. That
    // place becomes the camp. A raid walks on when it is less clear than a camp must be,
    // unless the camp is no clearer: in a tight room it would never stop early.
    inline bool MayStopShort(bool raid, float here, float camp, float need)
    {
        return !raid || here >= need || here >= camp;
    }

    // Deterministic slot offset on a ring: golden-angle direction from the
    // seed, ring radius plus up to 1yd of seeded variance so a ring reads as a
    // loose arc, not a drill formation.
    struct Offset
    {
        float dx;
        float dy;
    };

    inline Offset SlotOffset(uint32 seed, float ringRadius)
    {
        float const angle = static_cast<float>(seed) * kGoldenAngle;
        float const radius =
            ringRadius + static_cast<float>(seed % 101) / 100.0f;  // [+0, +1]
        return { radius * std::cos(angle), radius * std::sin(angle) };
    }

    // THE 5-MAN FOLLOW RING. At the stock 1.5yd follow distance four followers
    // on a GUID-seeded fan stood inside each other: sampled on the dev realm
    // 2026-10-30, 22% of out-of-combat member pairs in five-man groups were
    // under 1.5yd, in reach of the stock anti-stack shuffle, which then walked
    // them round each other. A GUID seed is as good as random for a guild
    // group's scattered GUIDs, so two members can draw nearly one bearing.
    // Seats are numbered instead, and on this ring the four seats stand at
    // least kSlotSpacingYd apart.
    inline constexpr float kPartyFollowRadiusYd = 3.0f;

    // Bearing of follower seat `slot` (0 for the first non-tank group member).
    inline float PartyFollowAngle(uint32 slot)
    {
        constexpr float kTwoPi = 2.0f * 3.14159265f;
        return std::fmod(static_cast<float>(slot) * kGoldenAngle, kTwoPi);
    }

    // Follow-fan angle for a raid: the member's SUBGROUP picks one of eight
    // ring segments behind/around the tank, and the seed fans within it — a
    // 40-bot raid trails as eight short arcs instead of one conga line whose
    // tail laps the corridor. `subGroup` is Player::GetSubGroup() (0..7).
    inline float RaidFollowAngle(uint8 subGroup, uint32 seed)
    {
        constexpr float kTwoPi = 2.0f * 3.14159265f;
        constexpr float kSegment = kTwoPi / 8.0f;
        float const center = static_cast<float>(subGroup % 8) * kSegment;
        // Seeded fan within ±kSegment/2 of the segment center.
        float const within =
            (static_cast<float>(seed % 101) / 100.0f - 0.5f) * kSegment;
        float angle = std::fmod(center + within, kTwoPi);
        if (angle < 0.0f)
            angle += kTwoPi;
        return angle;
    }
}

#endif  // _PLAYERBOT_DCFORMATION_H
