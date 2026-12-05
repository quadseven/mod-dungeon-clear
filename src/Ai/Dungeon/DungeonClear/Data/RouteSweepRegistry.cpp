/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "RouteSweepRegistry.h"

namespace
{
    // The maps, each earned by its own run data. Measured off acore_world.creature.
    //
    //   34 — Stormwind Stockade (issue #17). The reference geometry, and about as
    //   pure a case as the failure has. The first boss by DBC order (Targorr) sits
    //   105yd dead ahead of the entrance up the central axis, so the opening leg of
    //   the run is a straight 105yd corridor. Its cells flank that axis at 10-21yd
    //   against ~29yd of real aggro reach, on BOTH sides — so every fight spot in
    //   the hall is inside two neighbours at once, and there is no line to detour
    //   to. Every trash mob is rank-1 elite at lvl 23-25, which is why the Dynamic
    //   ceiling (thirds-of-an-elite against PullDynamicMaxLeeroyMobs * 3) reads
    //   comfortably safe while the room is not: live run tr-20260809-201248-2
    //   classified 35 LEEROY to 4 ADVANCED, and its one sized pull predicted 3 mobs
    //   and fought 7.
    //
    //   289 - Scholomance (issue #170). Deaths on the map from 2026-11-20 to
    //   11-28 were entry and hall trash (Diseased Ghoul 44, Risen Aberration 36,
    //   Neophyte 25, Adept 20), with 10-15 enemies engaged at death on average
    //   (Aberration 10.6, Necrofiend 12.6, Risen Guard 15.4): packs standing
    //   inside a neighbor's aggro chain into one fight when face-pulled. The
    //   sweep targets the pack the route enters first and drags a pack in a
    //   neighbor's aggro back to a camp instead of fighting it in place.
    uint32 const kSweepMaps[] =
    {
        34,     // The Stockade
        289,    // Scholomance
    };
}

bool RouteSweepRegistry::SweepsRoute(uint32 mapId)
{
    for (uint32 const id : kSweepMaps)
        if (id == mapId)
            return true;
    return false;
}
