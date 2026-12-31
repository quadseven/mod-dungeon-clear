/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _PLAYERBOT_DUNGEONCLEARRAIDIDLEHOSTILESVALUE_H
#define _PLAYERBOT_DUNGEONCLEARRAIDIDLEHOSTILESVALUE_H

#include <vector>

#include "Ai/Dungeon/DungeonClear/DcValueKeys.h"
#include "Ai/Dungeon/DungeonClear/Util/DcFormation.h"
#include "Value.h"

class PlayerbotAI;

// In a raid: every living hostile around the bot that is not fighting yet, with its place
// and weight, for DcFormation::RingBesideCrowd. Empty outside a raid. Forty members ask on
// every tick, so the grid is read once in two seconds; the packs that make a crowd stand.
class DungeonClearRaidIdleHostilesValue
    : public CalculatedValue<std::vector<DcFormation::CrowdSpot>>
{
public:
    DungeonClearRaidIdleHostilesValue(PlayerbotAI* botAI)
        : CalculatedValue<std::vector<DcFormation::CrowdSpot>>(botAI, DcKey::RaidIdleHostiles, 2000)
    {
    }

protected:
    std::vector<DcFormation::CrowdSpot> Calculate() override;
};

#endif
