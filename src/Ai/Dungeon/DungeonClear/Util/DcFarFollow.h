/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _DC_FAR_FOLLOW_H
#define _DC_FAR_FOLLOW_H

#include <cmath>
#include <cstddef>
#include <vector>

// The walk of a raider who came in late. Past sight distance the stock follow
// asks for one straight step toward its target, never for a way: where that step
// is refused it is asked again at the next thought, and the raider stands at the
// entrance while the whole raid waits for it. Such a raider walks the long path
// instead, one glide at a time, until the leader is in sight again.
//
// Pure arithmetic, header-only, kernel tested.
namespace DcFarFollow
{
    // One glide. Short enough that the creatures beside the way are asked about
    // again while the raider is still well short of them.
    inline constexpr float kGlideYards = 60.0f;

    // Added to the range at which a creature notices the raider.
    inline constexpr float kNoticeMarginYards = 2.0f;

    // No creature notices from farther than this, margin included.
    inline constexpr float kMostNoticeYards = 50.0f;

    // Floor between two looks for a way. A look builds the whole way on the
    // world's own thread, so who had to wait beside a creature looks less often:
    // what it waits for does not change in two seconds.
    inline constexpr unsigned kIssueMs = 2000;
    inline constexpr unsigned kWaitingIssueMs = 10000;

    inline unsigned LookAgainMs(bool lastLookWaited)
    {
        return lastLookWaited ? kWaitingIssueMs : kIssueMs;
    }

    // The same test the stock follow makes before its straight step.
    inline bool WalksTheWay(bool raid, float yardsToLeader2d, float sightYards)
    {
        return raid && yardsToLeader2d >= sightYards;
    }

    // A living creature beside the way and the range at which it notices. The
    // heights count, for the game measures in all three dimensions too: a cave's
    // way falls by more than one floor within a single glide.
    struct Notice
    {
        float x;
        float y;
        float z;
        float r;
    };

    inline float Yards(float dx, float dy, float dz)
    {
        return std::sqrt(dx * dx + dy * dy + dz * dz);
    }

    template <typename Point>
    float YardsToLeg(Notice const& n, Point const& a, Point const& b)
    {
        float const dx = b.x - a.x;
        float const dy = b.y - a.y;
        float const dz = b.z - a.z;
        float const len2 = dx * dx + dy * dy + dz * dz;
        float t = len2 > 0.0f
                      ? ((n.x - a.x) * dx + (n.y - a.y) * dy + (n.z - a.z) * dz) / len2
                      : 0.0f;
        t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
        return Yards(n.x - (a.x + t * dx), n.y - (a.y + t * dy), n.z - (a.z + t * dz));
    }

    // The part of `way` to walk now: way[0] is where the raider stands. It ends
    // at the glide's length, or at the last point before a leg that a living
    // creature would notice. Fewer than two points: stand and wait. A creature
    // that could notice the raider where it stands holds nobody back, for
    // standing there is no safer than walking on.
    template <typename Point>
    std::vector<Point> Glide(std::vector<Point> const& way, std::vector<Notice> const& notices)
    {
        std::vector<Point> out;
        if (way.empty())
            return out;
        out.push_back(way.front());
        float walked = 0.0f;
        for (std::size_t i = 1; i < way.size() && walked < kGlideYards; ++i)
        {
            Point const& a = way[i - 1];
            Point const& b = way[i];
            for (Notice const& n : notices)
            {
                if (YardsToLeg(n, way.front(), way.front()) <= n.r)
                    continue;
                if (YardsToLeg(n, a, b) <= n.r)
                    return out;
            }
            walked += Yards(b.x - a.x, b.y - a.y, b.z - a.z);
            out.push_back(b);
        }
        return out;
    }
}

#endif  // _DC_FAR_FOLLOW_H
