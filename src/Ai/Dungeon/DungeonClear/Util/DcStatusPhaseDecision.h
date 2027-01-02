/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCSTATUSPHASEDECISION_H
#define _PLAYERBOT_DCSTATUSPHASEDECISION_H

#include <cstddef>
#include <cstdint>
#include <string>

// Pure decision helper for DcStatusPublisher::BuildStatusPayload's navigation
// phase classification. Maps the advance action's per-tick phase token,
// resolved running conditional event name, target/route readiness, and live
// movement flag onto the addon's (state, detail) pair.
namespace DcStatusPhaseDecision
{
    // Pure freshness check matching DungeonEventExecutor::IsProgressFresh:
    // true only when an eventId is set, Drive ran within staleGapMs, and
    // stepIndex is still within the event's step count.
    inline bool IsEventProgressFresh(uint32_t eventId, uint32_t elapsedSinceDriveMs,
                                     uint32_t staleGapMs, uint32_t stepIndex,
                                     std::size_t stepCount)
    {
        return eventId != 0u && elapsedSinceDriveMs <= staleGapMs && stepIndex < stepCount;
    }
    struct Inputs
    {
        std::string phase;
        std::string runningEventName;  // non-empty only when ConditionalEventProgress resolved a live event
        bool        hasNextBoss = false;
        std::string bossName;
        bool        routeReady = false;
        bool        isMoving = false;
    };

    struct Status
    {
        std::string state;
        std::string detail;
    };

    inline Status Classify(Inputs const& in)
    {
        std::string const bossName = in.bossName.empty() ? "the boss" : in.bossName;

        if (in.phase == "event" && !in.runningEventName.empty())
            return {"event", "Running event: " + in.runningEventName + "."};

        if (in.phase == "recovering")
            return {"recovering", "Stuck; replanning the route to " + bossName + "."};

        if (in.phase == "pursuing")
            return {"pursuing", "Closing in on " + bossName + "."};

        if (in.hasNextBoss && (!in.routeReady || in.phase == "planning route"))
            return {"pathing", "Plotting a route to " + bossName + "."};

        if (in.phase == "swimming")
            return {"moving", in.hasNextBoss ? ("Swimming toward " + bossName + ".") : "Swimming."};

        if (in.phase == "moving" || in.isMoving)
            return {"moving", in.hasNextBoss ? ("En route to " + bossName + ".") : "Advancing."};

        return {"idle", in.hasNextBoss ? ("Holding near " + bossName + ".") : "Idle."};
    }
}

#endif  // _PLAYERBOT_DCSTATUSPHASEDECISION_H
