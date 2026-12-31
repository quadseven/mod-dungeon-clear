/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DCPANELEVENTDECISION_H
#define _PLAYERBOT_DCPANELEVENTDECISION_H

#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

// Pure decision helper for the addon boss-list panel's repeatable-event status.
// A repeatable conditional event is never latched (it must remain re-runnable
// after a wipe), so on its own it would keep reading "alive" for the entire
// run. Once the first real boss anchor sorting strictly after the event is
// reported dead, the party is past the event and the panel reports it "dead".
// Off-path events (e.g. sort key 99.0, with no boss sorting after them),
// non-repeatable events, and events already in a non-"alive" status keep their
// current status unchanged.
namespace DcPanelEventDecision
{
    struct PanelAnchor
    {
        std::uint32_t entry = 0;
        std::uint32_t orderKey = 0;
        bool          isBoss = true;
    };

    inline std::string ResolveRepeatableEventStatus(
        bool repeatable,
        std::string const& currentStatus,
        double eventOrderKey,
        std::vector<PanelAnchor> const& anchors,
        std::unordered_set<std::uint32_t> const& deadBossEntries)
    {
        if (!repeatable || currentStatus != "alive")
            return currentStatus;

        PanelAnchor const* nextBoss = nullptr;
        for (PanelAnchor const& anchor : anchors)
        {
            if (!anchor.isBoss || static_cast<double>(anchor.orderKey) <= eventOrderKey)
                continue;
            if (!nextBoss || anchor.orderKey < nextBoss->orderKey)
                nextBoss = &anchor;
        }
        if (nextBoss && deadBossEntries.count(nextBoss->entry))
            return "dead";
        return currentStatus;
    }
}

#endif  // _PLAYERBOT_DCPANELEVENTDECISION_H
