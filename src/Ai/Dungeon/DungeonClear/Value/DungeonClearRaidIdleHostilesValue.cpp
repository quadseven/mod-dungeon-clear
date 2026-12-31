/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "DungeonClearRaidIdleHostilesValue.h"

#include "Ai/Dungeon/DungeonClear/Util/DcPullPlanner.h"
#include "Playerbots.h"

std::vector<DcFormation::CrowdSpot> DungeonClearRaidIdleHostilesValue::Calculate()
{
    return bot->GetMap() && bot->GetMap()->IsRaid()
               ? DcPullPlanner::RaidIdleHostiles(bot, DcRestFloorDecision::kRaidCrowdYards * 2.0f)
               : std::vector<DcFormation::CrowdSpot>{};
}
