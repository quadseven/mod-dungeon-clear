/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "DcPartyState.h"

#include "DcRestFloorDecision.h"
#include "DcTickMemo.h"
#include "Util/DcPoolBots.h"
#include "DungeonClearMath.h"
#include "DungeonClearTuning.h"
#include "DungeonClearUtil.h"   // DC_PULL_* log macros
#include "Ai/Dungeon/DungeonClear/Settings/DcSettings.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include "AttackersValue.h"
#include "CellImpl.h"
#include "Config.h"
#include "Creature.h"
#include "CreatureGroups.h"
#include "GameObject.h"
#include "GridNotifiers.h"
#include "GridNotifiersImpl.h"
#include "Group.h"
#include "LFG.h"
#include "ItemTemplate.h"
#include "LootMgr.h"
#include "Log.h"
#include "ObjectMgr.h"
#include "InstanceScript.h"
#include "LootObjectStack.h"
#include "Map.h"
#include "ModelIgnoreFlags.h"
#include "MotionMaster.h"
#include "ObjectAccessor.h"
#include "Pet.h"
#include "PathGenerator.h"
#include "Player.h"
#include "Spell.h"
#include "SpellInfo.h"
#include "PlayerbotAIConfig.h"
#include "Playerbots.h"
#include "PlayerbotAI.h"
#include "Chat.h"
#include "ServerFacade.h"
#include "Timer.h"
#include "Util/DcPlayerbotsConfig.h"
#include "World.h"
#include "Ai/Dungeon/DungeonClear/Data/DungeonBossInfo.h"
#include "Ai/Dungeon/DungeonClear/Data/ScriptedPullRegistry.h"
#include "Ai/Dungeon/DungeonClear/Data/SealedEncounterRegistry.h"
#include "Ai/Dungeon/DungeonClear/DcPullContext.h"
#include "Ai/Dungeon/DungeonClear/Util/ChunkedPathfinder.h"
#include "Ai/Dungeon/DungeonClear/Util/DcCombatFlag.h"
#include "Ai/Dungeon/DungeonClear/Util/DcLeaderSignal.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRezRecovery.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRun.h"
#include "Ai/Dungeon/DungeonClear/Util/DcPartyWaitDecision.h"
#include "Ai/Dungeon/DungeonClear/Util/DcSameInstance.h"
#include "Ai/Dungeon/DungeonClear/Util/DcSmartRest.h"
#include "Ai/Dungeon/DungeonClear/Util/DungeonPathFollower.h"
#include "Ai/Dungeon/DungeonClear/Util/NavmeshSnap.h"
#include "Ai/Dungeon/DungeonClear/Value/DungeonClearLiveBossValue.h"
#include "Ai/Dungeon/DungeonClear/DcApproachState.h"
#include "Ai/Dungeon/DungeonClear/DcValueKeys.h"
#include "Ai/Dungeon/DungeonClear/Util/DcPlayerbotCompat.h"

float DcPartyState::RestMinHpPct(Player* bot)
{
    // Per-run override wins: the group set a health rest target for this run, and
    // DungeonClearNeedsEatTrigger makes bots actually eat up to it, so we use it
    // verbatim (no playerbots clamp — even a target above AlmostFullHealth is
    // reachable now). 0 means "inherit" and falls through.
    if (uint32 const target = DcSettings::GetUInt(bot, "RestHealthPct"))
        return static_cast<float>(target);

    // 90% is our "topped up enough to pull" ceiling. Clamp it to the level bots
    // actually eat back up to (Playerbots.AlmostFullHealth, default 85) so the
    // gate never waits on HP a bot won't restore on its own.
    return std::min(90.0f, static_cast<float>(DcPbConfig::AlmostFullHealth()));
}
float DcPartyState::RestMinMpPct(Player* bot)
{
    // Per-run override wins; see RestMinHpPct. DungeonClearNeedsDrinkTrigger makes
    // bots drink up to this target, so it stays reachable above HighMana too.
    if (uint32 const target = DcSettings::GetUInt(bot, "RestManaPct"))
        return static_cast<float>(target);

    // 75% ceiling, clamped to the level bots actually drink back up to
    // (Playerbots.HighMana, default 65). Bots stop drinking at HighMana, so a
    // higher gate would strand the tank waiting on slow natural mana regen.
    return std::min(75.0f, static_cast<float>(DcPbConfig::HighMana()));
}
bool DcPartyState::IsSeatedHealer(Player* member)
{
    if (!member)
        return false;
    Group* group = member->GetGroup();
    if (!group)
        return false;
    for (Group::MemberSlot const& slot : group->GetMemberSlots())
        if (slot.guid == member->GetGUID())
            return (slot.roles & lfg::PLAYER_ROLE_HEALER) != 0;
    return false;
}

DcRestFloorDecision::Role DcPartyState::RoleOf(Player* member)
{
    if (PlayerbotAI::IsTank(member))
        return DcRestFloorDecision::Role::Tank;
    if (IsSeatedHealer(member) || PlayerbotAI::IsHeal(member))
        return DcRestFloorDecision::Role::Healer;
    return DcRestFloorDecision::Role::Damage;
}

bool DcPartyState::GatesOnMana(Player* member)
{
    if (!member || member->GetMaxPower(POWER_MANA) == 0)
        return false;  // no mana pool at all (warrior, rogue, death knight)
    DcRestFloorDecision::Power power = DcRestFloorDecision::Power::Other;
    switch (member->getPowerType())
    {
        case POWER_MANA:   power = DcRestFloorDecision::Power::Mana;   break;
        case POWER_RAGE:   power = DcRestFloorDecision::Power::Rage;   break;
        case POWER_ENERGY: power = DcRestFloorDecision::Power::Energy; break;
        default: break;
    }
    return DcRestFloorDecision::GatesOnMana(power, member->getClass() == CLASS_DRUID,
                                            RoleOf(member));
}

float DcPartyState::HealerManaPct(Player* bot)
{
    if (!bot)
        return -1.0f;
    Group* group = bot->GetGroup();
    if (!group)
        return -1.0f;
    std::vector<DcRestFloorDecision::HealerCandidate> members;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* m = ref->GetSource();
        if (!m || !m->IsAlive() || !DcSameInstance(m, bot) || !GatesOnMana(m))
            continue;
        DcRestFloorDecision::HealerCandidate c;
        c.seatedHealer = IsSeatedHealer(m);
        c.healStrategy = PlayerbotAI::IsHeal(m);
        c.manaPct = 100.0f * float(m->GetPower(POWER_MANA)) / float(m->GetMaxPower(POWER_MANA));
        members.push_back(c);
    }
    return DcRestFloorDecision::HealerManaPct(members);
}

namespace
{
    // (HasUsableDrink is DcPartyState::HasUsableDrink, shared with the needs-drink trigger.)
    // Whether `member` holds a drink it is old enough to use. A member with no
    // PlayerbotAI is a real player: their client drinks, so assume yes. The
    // playerbots "drink" inventory qualifier walks spell category 59 items and
    // keeps only the ones CanUseItem accepts, which is exactly the property that
    // matters: a level 35 mage holding level 55 water (RequiredLevel 55) has
    // nothing in this list and can never drink it.

    // The floors one member is held to under a scaled gate. The drink probe runs
    // only when the member is short of the STOCK mana floor, so a healthy party
    // pays nothing for it.
    DcRestFloorDecision::Floors ScaledFloors(Player* member, float minHpPct, float minMpPct,
                                             DcRestFloorDecision::Risk risk, bool waiveDamageMana,
                                             bool ordered, std::uint32_t waitedMs)
    {
        DcRestFloorDecision::Member m;
        m.waitedMs = waitedMs;
        m.role = DcPartyState::RoleOf(member);
        m.manaWaived = waiveDamageMana;
        m.ordered = ordered;
        uint32 const maxMp = member->GetMaxPower(POWER_MANA);
        m.usesMana = DcPartyState::GatesOnMana(member);
        if (m.usesMana)
        {
            float const mpPct = 100.0f * float(member->GetPower(POWER_MANA)) / float(maxMp);
            if (mpPct < minMpPct)
                m.canDrink = DcPartyState::HasUsableDrink(member);
        }
        return DcRestFloorDecision::FloorsFor(m, minHpPct, minMpPct, risk);
    }

    // The next fight's risk (DcRestFloorDecision::ClassifyRisk), read from the
    // lowest living same-map party level against the next boss's template level.
    DcRestFloorDecision::Risk NextFightRisk(Player* bot, AiObjectContext* context)
    {
        bool bossPull = false;
        int nextBossLevel = 0;
        if (context)
        {
            std::optional<DungeonBossInfo> const next =
                context->GetValue<std::optional<DungeonBossInfo>>(DcKey::NextDungeonBoss)->Get();
            if (next && next->kind == DungeonAnchorKind::Boss)
            {
                bossPull = DcTickMemoAccess::AtBossEngage(bot, context, *next);
                if (CreatureTemplate const* tmpl = sObjectMgr->GetCreatureTemplate(next->entry))
                    nextBossLevel = static_cast<int>(tmpl->maxlevel);
            }
        }
        int lowest = 0;
        if (Group* group = bot->GetGroup())
        {
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->GetSource();
                if (!member || !DcSameInstance(member, bot) || member->isDead())
                    continue;
                int const level = static_cast<int>(member->GetLevel());
                if (lowest == 0 || level < lowest)
                    lowest = level;
            }
        }
        else
            lowest = static_cast<int>(bot->GetLevel());
        bool const raid = bot->GetMap() && bot->GetMap()->IsRaid();
        return DcRestFloorDecision::ClassifyRisk(bossPull, raid, lowest, nextBossLevel);
    }

    bool PartyReadyImpl(Player* bot, float minHpPct, float minMpPct, float maxSpread,
                        Position const* spreadAnchor, float maxTankGap,
                        DcRestFloorDecision::Risk const* risk, bool waiveDamageMana,
                        bool ordered, std::uint32_t waitedMs);
}

bool DcPartyState::IsPartyReady(Player* bot, float minHpPct, float minMpPct, float maxSpread,
                                Position const* spreadAnchor, float maxTankGap)
{
    return PartyReadyImpl(bot, minHpPct, minMpPct, maxSpread, spreadAnchor, maxTankGap, nullptr,
                          false, false, 0);
}

bool DcPartyState::IsPartyReady(Player* bot, RestGate const& rest, float maxSpread,
                                Position const* spreadAnchor, float maxTankGap)
{
    return PartyReadyImpl(bot, rest.minHp, rest.minMp, maxSpread, spreadAnchor, maxTankGap,
                          (rest.scaled || rest.ordered) ? &rest.risk : nullptr, rest.waiveDamageMana,
                          rest.ordered, rest.waitedMs);
}

namespace
{
bool PartyReadyImpl(Player* bot, float minHpPct, float minMpPct, float maxSpread,
                    Position const* spreadAnchor, float maxTankGap,
                    DcRestFloorDecision::Risk const* risk, bool waiveDamageMana, bool ordered,
                    std::uint32_t waitedMs)
{
    if (!bot)
        return false;
    Group* group = bot->GetGroup();
    if (!group)
        return true;  // Solo tank — always "ready."

    // One member's readiness against the bars. Factored so the strict 5-man
    // walk and the raid quorum walk below judge a member identically.
    auto const memberMeetsBars = [&](Player* member)
    {
        if (member != bot)
        {
            float const spread = spreadAnchor ? member->GetDistance(*spreadAnchor)
                                              : bot->GetDistance(member);
            if (spread > maxSpread)
                return false;
            // Absolute tank<->member backstop (camp-anchored mode only): a stale
            // camp sitting where the party stands passes the anchored spread
            // forever while the tank glides away — cap the real gap too.
            if (maxTankGap > 0.0f && bot->GetDistance(member) > maxTankGap)
                return false;
        }
        float hpFloor = minHpPct;
        float mpFloor = minMpPct;
        if (risk)
        {
            DcRestFloorDecision::Floors const f = ScaledFloors(member, minHpPct, minMpPct, *risk,
                                                                   waiveDamageMana, ordered, waitedMs);
            hpFloor = f.hp;
            mpFloor = f.mp;
        }
        if (member->GetHealthPct() < hpFloor)
            return false;
        if (DcPartyState::GatesOnMana(member))
        {
            uint32 const maxMp = member->GetMaxPower(POWER_MANA);
            if (maxMp > 0)
            {
                float const mpPct = 100.0f * float(member->GetPower(POWER_MANA)) / float(maxMp);
                if (mpPct < mpFloor)
                    return false;
            }
        }
        return true;
    };

    // RAID QUORUM form: with 10-40 members, all-or-nothing readiness pins the
    // whole run on any one straggler forever. Ready when every TANK and HEALER
    // meets the bars (the roles a pull genuinely cannot start without) AND at
    // least RaidReadyQuorumPct of living same-map members meet them AND no
    // failing member is still visibly walking in (isMoving — someone closing
    // will pass in a moment; releasing under them wastes the wait). A wedged
    // straggler (failing, stationary) is quorum-tolerated and left to the
    // stranded-recovery ladder. Dungeons keep the strict every-member walk.
    // Boss musters stay strict on top of this via the Plan C muster gate.
    bool const raid = bot->GetMap() && bot->GetMap()->IsRaid();
    uint32 living = 0;
    uint32 meeting = 0;

    // A healer the wait went on without is a straggler like any other until it has
    // been near the tank once more.
    PlayerbotAI* const ownAI = raid ? GET_PLAYERBOT_AI(bot) : nullptr;
    DcRunState* const run = ownAI ? &DcRun::Of(ownAI->GetAiObjectContext()) : nullptr;
    auto const letGo = [&](Player* member)
    {
        if (!run || run->farHealersLetGo.empty())
            return false;
        auto const it = std::find(run->farHealersLetGo.begin(), run->farHealersLetGo.end(), member->GetGUID());
        if (it == run->farHealersLetGo.end())
            return false;
        if (bot->GetDistance(member) > DcPartyWaitDecision::kRegroupMaxYards)
            return true;
        run->farHealersLetGo.erase(it);
        return false;
    };

    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->GetSource();
        if (!member)
            continue;
        if (!DcSameInstance(member, bot))
            continue;   // another copy of this dungeon is not "here": see DcSameInstance.h
        if (member->isDead())
            continue;  // Dead members hold the run via DcRezRecovery::IsPending
                       // (or, with PostCombatRez off / recovery unviable, the
                       // party-died bailout) — never via these readiness floors.
                       // The moment one is rezzed they re-enter this walk as a
                       // living-but-low member and the floors hold the tank
                       // while they eat/drink back up.

        bool const left = letGo(member);
        bool const ok = memberMeetsBars(member);
        if (!raid)
        {
            if (!ok)
                return false;
            continue;
        }

        ++living;
        if (ok)
        {
            ++meeting;
            continue;
        }
        if (left)
            continue;
        if (member == bot || PlayerbotAI::IsTank(member) || PlayerbotAI::IsHeal(member))
            return false;
        if (member->isMoving())
            return false;
    }

    if (!raid)
        return true;
    if (!living)
        return false;
    uint32 const quorumPct = DcSettings::GetUInt(bot, "RaidReadyQuorumPct");
    return meeting * 100 >= living * quorumPct;
}
}  // namespace
DcPartyState::SpreadGate DcPartyState::GetSpreadGate(Player* bot, AiObjectContext* context)
{
    // Through DcSettings (NOT raw sConfigMgr) so a per-run addon override of
    // PartyMaxSpread actually takes effect — the registry marks it
    // player-facing, and reading conf directly here silently ignored it.
    SpreadGate gate{DcSettings::GetFloat(bot, "PartyMaxSpread"), nullptr};
    if (!context)
        return gate;

    // A PARTY WITH A RIDER IN IT IS NOT MEASURED BY SPREAD. Distances between a
    // drake and a member on foot — or between two drakes on their lanes — say
    // nothing about readiness, and the driver that put them there owns cohesion
    // until they are all on foot again (The Oculus's flight driver; Trial of the
    // Champion's joust driver, which holds the tank off the ladder anyway).
    if (Group* const group = bot->GetGroup())
    {
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* const m = ref->GetSource();
            if (m && m->GetMapId() == bot->GetMapId() && m->IsAlive() && m->GetVehicle())
            {
                gate.maxSpread = 100000.0f;
                return gate;
            }
        }
    }

    DcPullContext const& pull =
        context->GetValue<DcPullContext&>(DcKey::PullContext)->Get();
    // Waive the spread requirement ONLY while a pull maneuver is actually
    // holding the party at camp — see the header comment for the full why.
    if (DcLeaderSignal::IsPullPhaseHolding(static_cast<uint32>(pull.phase)))
    {
        gate.maxSpread = 100000.0f;
        return gate;
    }
    // SEALED ENCOUNTER, final approach: a tighter, TANK-anchored clump that
    // overrides both the setting and the camp anchor below.
    //
    // The boss's room locks the instant the encounter starts (an InstanceScript
    // DOOR_TYPE_ROOM door — see SealedEncounterRegistry), so the party has to cross
    // the threshold WITH the tank, not 25yd behind it. And the camp anchor is
    // actively wrong here: with the tank at the doorway it is still only ~45yd from
    // Selin's camp, inside the 60yd tank-gap backstop, so a party legitimately "set"
    // at a camp 70yd back passes every generic tolerance while being nowhere near
    // able to follow the tank in.
    //
    // Scoped to approachRadius of the boss so nothing else about the run changes, and
    // sized to what follow-tank actually delivers (it trails at min(followDistance,
    // 6yd)), so in the healthy case this costs nothing and only a real straggler
    // holds the tank. The hard "nobody outside the room" guarantee is the muster in
    // DungeonClearAtBossTrigger; this is what makes it satisfiable quickly instead of
    // being a long wait parked inside the boss's aggro radius.
    //
    // NOT while a SCRIPTED STAGE is in flight, and this is load-bearing rather than
    // tidy: a stage ORDERS the followers to hold at its camp, and Selin's camp is
    // 71.6yd from him — so a tank-anchored 10yd gate asks the party to be somewhere it
    // has been forbidden to go, and can never pass. Live (tr-20260803-133734-1): a
    // stage that failed to retire left the party camp-held while the tank sat inside
    // the approach radius, and the log filled with "advance yielding: party not ready
    // — waiting on Emandy, Toogo, Jecini (out of range)" for two and a half minutes.
    // Exactly the circular gate the camp anchor below exists to avoid, reintroduced
    // one branch earlier. The stage's own camp hold owns the party until it retires;
    // only then does the approach clump have any business tightening anything.
    if (std::optional<DungeonBossInfo> const next =
            pull.scriptedStage >= 0
                ? std::nullopt
                : context->GetValue<std::optional<DungeonBossInfo>>(DcKey::NextDungeonBoss)->Get())
    {
        if (next->kind == DungeonAnchorKind::Boss)
        {
            if (SealedEncounterRow const* const sealed =
                    SealedEncounterRegistry::Find(bot->GetMapId(), next->entry))
            {
                if (SealedEncounterRegistry::InApproachRange(
                        *sealed, bot->GetPositionX(), bot->GetPositionY(),
                        bot->GetPositionZ(), next->x, next->y, next->z))
                {
                    gate.maxSpread = sealed->musterSpread;
                    gate.anchor = nullptr;   // the TANK, never the camp
                    return gate;
                }
            }
        }
    }

    // STRAGGLER WAIVER (mod-dungeon-clear#144): the between-pulls wait went on
    // without a living member lagging in sight. Measure against the tank, within
    // sight range, so that member neither holds the gate nor can be left far behind
    // unbounded. After the sealed-encounter clump above, which still binds.
    if (StragglerWaived(DcRun::Of(context), getMSTime()))
    {
        gate.maxSpread = std::max(gate.maxSpread, DcPartyWaitDecision::kRegroupMaxYards);
        gate.anchor = nullptr;
        gate.maxTankGap = DcPartyWaitDecision::kRegroupMaxYards;
        return gate;
    }

    // Pull mode between maneuvers (Idle): hold-at-camp still pins the party at
    // the camp, so "caught up" must be measured against the camp, not the tank —
    // otherwise a camp standoff at/over PartyMaxSpread deadlocks the run (see
    // the header comment on SpreadGate). (0,0,0) camp = unset, fall back.
    if (context->GetValue<bool>(DcKey::PullMode)->Get() && pull.HasCamp())
    {
        gate.anchor = &pull.camp;
        // Camp-anchored backstop: members set at a live camp are by construction
        // within PartyMaxSpread + the camp's own standoff behind the tank
        // (PullSetback normally, drag-extended up to PullMaxDrag for clearance /
        // LOS-break camps), so this cap never trips in healthy states. It only
        // bites when the camp has gone stale at the party's feet — the case
        // where the anchored spread alone passes forever while the tank glides
        // away (the scout-runaway gap).
        float const setback = DcSettings::GetFloat(bot, "PullSetback");
        float const maxDrag = DcSettings::GetFloat(bot, "PullMaxDrag");
        gate.maxTankGap = gate.maxSpread + std::max(setback, maxDrag);

        // A CAMP THE TANK HAS LEFT BEHIND IS NO ANCHOR. Past maxTankGap a member
        // standing AT the camp fails the backstop, and one standing with the tank
        // fails the camp spread — no position passes both, so the gate is closed
        // for good. Measure against the tank instead: the party is with it, and the
        // next pull stamps a fresh camp. Live (tr-20261018-230400-6): the camp stayed
        // at the throne-room door while the fight carried everyone 105yd south to the
        // Emperor's standoff; every member's recall latched RAN AWAY, and the tank
        // held "Waiting on Yidama, Zesh, Moge (out of range)" with all three within
        // 23yd of it for sixteen minutes. Stranded recovery measures to the tank, so
        // it never saw them.
        if (DungeonClearMath::CampAnchorIsStale(bot->GetExactDist2d(&pull.camp),
                                                gate.maxTankGap))
        {
            gate.anchor = nullptr;
            gate.maxTankGap = 0.0f;
        }
    }
    return gate;
}
DcPartyState::SpreadGate DcPartyState::LeaderGate(Player* bot)
{
    SpreadGate own;
    if (!bot)
        return own;
    own.maxSpread = DcSettings::GetFloat(bot, "PartyMaxSpread");
    Player* leader = DcLeaderSignal::FindLeaderTank(bot);
    if (!leader)
        return own;
    PlayerbotAI* leaderAI = GET_PLAYERBOT_AI(leader);
    if (!leaderAI)
        return own;   // a real-player leader runs no DC gate to be inside of
    return GetSpreadGate(leader, leaderAI->GetAiObjectContext());
}

float DcPartyState::LeaderEffectiveMaxSpread(Player* bot)
{
    if (!bot)
        return 0.0f;
    float const own = DcSettings::GetFloat(bot, "PartyMaxSpread");
    Player* leader = DcLeaderSignal::FindLeaderTank(bot);
    if (!leader)
        return own;
    PlayerbotAI* leaderAI = GET_PLAYERBOT_AI(leader);
    if (!leaderAI)
        return own;   // a real-player leader runs no DC gate to be inside of
    return GetSpreadGate(leader, leaderAI->GetAiObjectContext()).maxSpread;
}

bool DcPartyState::StragglerWaived(DcRunState const& run, std::uint32_t nowMs)
{
    return run.stragglerWaivedUntilMs != 0 &&
           static_cast<int32>(run.stragglerWaivedUntilMs - nowMs) > 0;
}

void DcPartyState::WaiveStragglers(DcRunState& run, std::uint32_t nowMs)
{
    uint32 const until = nowMs + DC_STRAGGLER_WAIVER_MS;
    run.stragglerWaivedUntilMs = until ? until : 1u;
}

DcPartyState::FarHealers DcPartyState::FindFarHealers(Player* bot)
{
    FarHealers out;
    Group* const group = bot ? bot->GetGroup() : nullptr;
    if (!group)
        return out;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* const member = ref->GetSource();
        if (!member || !member->IsAlive() || !DcSameInstance(member, bot) || !PlayerbotAI::IsHeal(member))
            continue;
        ++out.livingHealers;
        // A tank is never left, and a real player is never left behind.
        if (member == bot || PlayerbotAI::IsTank(member) || !GET_PLAYERBOT_AI(member) ||
            bot->GetDistance(member) <= DcPartyWaitDecision::kRegroupMaxYards)
            continue;
        out.guids.push_back(member->GetGUID());
        out.names += (out.names.empty() ? "" : ", ") + member->GetName();
    }
    return out;
}

bool DcPartyState::DamageManaWaived(DcRunState const& run, std::uint32_t nowMs)
{
    return run.damageManaWaivedUntilMs != 0 &&
           static_cast<int32>(run.damageManaWaivedUntilMs - nowMs) > 0;
}

void DcPartyState::WaiveDamageMana(DcRunState& run, std::uint32_t nowMs)
{
    uint32 const until = nowMs + DC_DAMAGE_MANA_WAIVER_MS;
    run.damageManaWaivedUntilMs = until ? until : 1u;
}

bool DcPartyState::HasUsableDrink(Player* member)
{
    PlayerbotAI* memberAI = GET_PLAYERBOT_AI(member);
    if (!memberAI)
        return true;
    return !memberAI->GetAiObjectContext()
                ->GetValue<std::vector<Item*>>("inventory items", "drink")->Get().empty();
}

bool DcPartyState::RaidSizeHold(Player* bot, AiObjectContext* context)
{
    return bot && context && bot->GetMap() && bot->GetMap()->IsRaid() &&
           context->GetValue<DcPullContext&>(DcKey::PullContext)->Get().decision ==
               DcPullDecisionCode::OversizeHold;
}
float DcPartyState::RaidSizeHoldBar(Player* member, Player* leader, bool mana)
{
    PlayerbotAI* leaderAI = leader ? GET_PLAYERBOT_AI(leader) : nullptr;
    if (!member || !leaderAI || !RaidSizeHold(member, leaderAI->GetAiObjectContext()))
        return 0.0f;
    DcRestFloorDecision::Role const role = RoleOf(member);
    if (!mana)
        return DcRestFloorDecision::RaidSizeHoldHp(role);
    return GatesOnMana(member) ? DcRestFloorDecision::RaidSizeHoldMana(role) : 0.0f;
}
DcPartyState::RestGate DcPartyState::GetRestGate(Player* bot, AiObjectContext* context)
{
    RestGate gate;  // 0/0 — spread-only readiness
    if (!bot)
        return gate;
    // Smart Rest's latch owns recovery; the floors stay 0 there (unchanged
    // behaviour, just centralised so the panel and the gate read one body).
    if (DcSmartRest::Enabled(bot))
        return gate;
    // Flagged with no fight behind it: nobody can eat or drink, so waiting on
    // HP/mana is a deadlock. See the header.
    if (DcCombatFlag::IsPhantomFlag(bot, context))
        return gate;

    // THE RAID MUSTER'S OWN OVERRIDE MUST NOT FEED THIS GATE.
    //
    // Plan C's pre-boss muster pushes RestHealthPct/RestManaPct to 100 for the
    // run so bots actually eat and drink all the way to the bars. That is a REST
    // DRIVE, not a readiness bar, and reading it back here closes a loop the
    // muster cannot get out of:
    //
    //   IsBetweenPullsReady is the LAST gate in DungeonClearAtBossTrigger; the
    //   muster's phase machine lives in DungeonClearEngageBossAction, i.e.
    //   BEHIND that trigger. With the floors at 100/100 the gate is effectively
    //   unsatisfiable in a raid — IsPartyReady is strict on every tank and
    //   healer, and one priest single-target buffing thirty-nine people is a
    //   healer who is never at full mana. So the trigger stays down, the engage
    //   action never runs, the muster's clocks are never SAMPLED, and every one
    //   of its budgets (rest / rebuff / whole-muster) silently cannot fire.
    //
    // Live at Vaelastrasz, 2026-08-28, five concurrent 40-mans on a 60s ceiling:
    // the kernel was evaluated three times in 126s (13:28:40, 13:29:32,
    // 13:30:46) and released 66s late; the other four ran 77s, 89s, 116s and
    // 218s. Nothing was wrong with DcRaidMusterDecision — it was never asked.
    //
    // The top-off is not lost by waiving the floors here: the muster's own
    // staged/topped snapshot still enforces it, and unlike this gate it is
    // timeout-bounded.
    if (DcRun::Of(context).musterRestOverride)
        return gate;

    gate.minHp = RestMinHpPct(bot);
    gate.minMp = RestMinMpPct(bot);
    // How long the current between-pulls wait has run: the clock the no-drink
    // damage dealer's bound reads (mod-dungeon-clear#113).
    {
        uint32 const since =
            context->GetValue<DcApproachState&>(DcKey::ApproachState)->Get().partyNotReadySinceMs;
        gate.waitedMs = since ? getMSTimeDiff(since, getMSTime()) : 0;
    }

    // RISK SCALING (DcRestFloorDecision). Only the STOCK floors are scaled. A
    // RestHealthPct / RestManaPct the operator set is an order and is held
    // verbatim, the same way the raid muster's push to 100 is (returned above).
    if (!DcSettings::GetUInt(bot, "RestHealthPct") && !DcSettings::GetUInt(bot, "RestManaPct"))
    {
        gate.scaled = true;
        gate.risk = NextFightRisk(bot, context);
        gate.waiveDamageMana = DamageManaWaived(DcRun::Of(context), getMSTime());
    }
    else
    {
        // An operator's floor is held verbatim, except for a member that cannot
        // drink: standing still will not get it there (mod-dungeon-clear#134).
        gate.ordered = true;
        gate.risk = NextFightRisk(bot, context);
        gate.waiveDamageMana = DamageManaWaived(DcRun::Of(context), getMSTime());
    }
    return gate;
}
bool DcPartyState::IsBetweenPullsReady(Player* bot, AiObjectContext* context, bool requireNoLoot)
{
    if (!bot || !context)
        return false;
    // Post-combat rez recovery: a dead same-map member holds the tank outright.
    // Placed AHEAD of the Smart Rest branch split so it binds in BOTH branches
    // (Smart Rest is off by default) — with the party-died bailout relaxed,
    // this is what keeps advance/at-boss/pull parked over a corpse while the
    // elected rezzer works. See DcRezRecovery.
    if (DcRezRecovery::IsPending(bot))
        return false;
    if (DcSmartRest::Enabled(bot))
    {
        // Update the latch BEFORE the loot early-out, so it stays live (and
        // the followers keep drinking toward full) even while the party loots.
        // This gate is the latch's one update site — both memo slots (strict
        // trigger-side, loose action-side) land here, and UpdateLatch is
        // idempotent within a tick, so double evaluation is safe. Do NOT move
        // the update into DcTickMemo: the loot-yield path must refresh it too.
        bool const latched = DcSmartRest::UpdateLatch(bot, context);
        if (requireNoLoot && context->GetValue<bool>(DcKey::Stock::HasAvailableLoot)->Get())
            return false;
        SpreadGate const gate = GetSpreadGate(bot, context);
        // Thresholds 0 = spread-only readiness; recovery is the latch's job.
        return !latched &&
               IsPartyReady(bot, 0.0f, 0.0f, gate.maxSpread, gate.anchor, gate.maxTankGap);
    }
    if (requireNoLoot && context->GetValue<bool>(DcKey::Stock::HasAvailableLoot)->Get())
        return false;
    SpreadGate const gate = GetSpreadGate(bot, context);
    RestGate const rest = GetRestGate(bot, context);
    return IsPartyReady(bot, rest, gate.maxSpread, gate.anchor, gate.maxTankGap);
}
bool DcPartyState::IsScriptedStageMustering(Player* bot, AiObjectContext* context)
{
    if (!bot || !context)
        return false;

    DcPullContext& pull = context->GetValue<DcPullContext&>(DcKey::PullContext)->Get();

    // Only ever gates the START of a stage. A maneuver already in flight has the
    // pack tagged and is running it home; holding there would strand the tank
    // mid-drag, which is the failure this whole pipeline is built to avoid.
    bool const stagePending = pull.scriptedStage < 0 && pull.phase == DcPullPhase::Idle &&
                              DcTickMemoAccess::ScriptedStage(bot, context) != nullptr;

    // Phantom flag: nobody can eat or drink while flagged, so a floor waited on
    // there can never be met. Same waiver, same reason, as GetRestGate's. (An
    // ARMED muster still holds its substance floor first — see minMs below —
    // which gives the phantom-recovery hatch a few seconds to clear the flag.)
    //
    // HP AND MANA ONLY. The spread limit is waived (0 would mean "everyone stands
    // exactly on the tank" — IsPartyReady compares `spread > maxSpread` — not "no
    // limit"), because spread is the business of IsBetweenPullsReady one rung
    // earlier and has already passed by the time we are asked.
    //
    // A corpse on this map is NOT "topped up". IsPartyReady skips the dead by
    // design (rez recovery holds the run), but when recovery is not pending — no
    // viable rezzer, or the death is one tick old — the gate passed over the
    // corpse and stages armed short-handed within 10s of a death
    // (tr-20260806-172345-34: healer dies, "muster over after 1s", tank dead 8s
    // into the stage). The muster budget still bounds the wait.
    bool const toppedUp =
        !stagePending || DcCombatFlag::IsPhantomFlag(bot, context) ||
        (!HasDeadSameMapMember(bot) &&
         IsPartyReady(bot, DC_SCRIPTED_PULL_MUSTER_HP, DC_SCRIPTED_PULL_MUSTER_MP,
                      /*maxSpread*/ 100000.0f, /*spreadAnchor*/ nullptr,
                      /*maxTankGap*/ 0.0f));

    uint32 const now = getMSTime();
    uint32 const prev = pull.scriptedMusterSince;
    uint32 musterSince = prev;
    bool const hold = DungeonClearMath::ShouldMusterForScriptedStage(
        stagePending, toppedUp, musterSince, now, DC_SCRIPTED_PULL_MUSTER_MS,
        DC_SCRIPTED_PULL_MUSTER_MIN_MS, musterSince);
    pull.scriptedMusterSince = musterSince;

    // Log the two EDGES only. The latch deliberately stays armed past the timeout
    // (so one stage cannot muster twice), which means "latched and not holding" is
    // the steady state after the budget is spent, not an event — deriving the old
    // hold from the old stamp is what keeps this to two lines per muster instead of
    // one per tick.
    bool const wasHolding = prev != 0 && now >= prev && (now - prev) < DC_SCRIPTED_PULL_MUSTER_MS;
    if (!wasHolding && hold)
        DC_PULL_INFO("[DC:{}] scripted-pull: mustering before the next stage — the party "
                     "is below {:.0f}% HP / {:.0f}% mana (up to {}s)", bot->GetName(),
                     DC_SCRIPTED_PULL_MUSTER_HP, DC_SCRIPTED_PULL_MUSTER_MP,
                     DC_SCRIPTED_PULL_MUSTER_MS / 1000);
    else if (wasHolding && !hold)
        DC_PULL_INFO("[DC:{}] scripted-pull: muster over after {}s ({})",
                     bot->GetName(), (now - prev) / 1000,
                     toppedUp ? "party topped up — arming the stage"
                              : "budget spent — arming on the ordinary floors");
    return hold;
}

bool DcPartyState::IsScriptedMusterHolding(Player* bot, AiObjectContext* context)
{
    if (!bot || !context)
        return false;
    DcPullContext const& pull = context->GetValue<DcPullContext&>(DcKey::PullContext)->Get();
    if (pull.scriptedMusterSince == 0)
        return false;  // no muster armed (or released topped-up)
    uint32 const now = getMSTime();
    // A stale stamp past the budget is the "armed forever so it never re-fires"
    // steady state, not a hold.
    return now >= pull.scriptedMusterSince &&
           now - pull.scriptedMusterSince < DC_SCRIPTED_PULL_MUSTER_MS;
}

bool DcPartyState::HasDeadSameMapMember(Player* bot)
{
    if (!bot)
        return false;
    Group* group = bot->GetGroup();
    if (!group)
        return false;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->GetSource();
        if (member && DcSameInstance(member, bot) && member->isDead())
            return true;
    }
    return false;
}

std::uint32_t DcPartyState::OutOfRangeMemberCount(Player* bot, float maxSpread,
                                                  Position const* spreadAnchor,
                                                  float maxTankGap,
                                                  float withinYardsOfTank)
{
    if (!bot)
        return 0;
    Group* group = bot->GetGroup();
    if (!group)
        return 0;

    std::uint32_t count = 0;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->GetSource();
        if (!member || member == bot)
            continue;
        if (!member->IsAlive() || !DcSameInstance(member, bot))
            continue;
        // Only bots are teleported; a human is never relocated.
        if (!GET_PLAYERBOT_AI(member))
            continue;
        float const spread = spreadAnchor ? member->GetDistance(*spreadAnchor)
                                          : bot->GetDistance(member);
        bool const stray = spread > maxSpread ||
                           (maxTankGap > 0.0f && bot->GetDistance(member) > maxTankGap);
        if (!stray)
            continue;
        if (withinYardsOfTank > 0.0f && bot->GetDistance(member) > withinYardsOfTank)
            continue;
        ++count;
    }
    return count;
}

float DcPartyState::FarthestStrayGap(Player* bot, float maxSpread, Position const* spreadAnchor,
                                     float maxTankGap)
{
    if (!bot)
        return -1.0f;
    Group* group = bot->GetGroup();
    if (!group)
        return -1.0f;

    float farthest = -1.0f;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->GetSource();
        // The same members OutOfRangeMemberCount counts.
        if (!member || member == bot)
            continue;
        if (!member->IsAlive() || !DcSameInstance(member, bot))
            continue;
        if (!GET_PLAYERBOT_AI(member))
            continue;
        float const gap = bot->GetDistance(member);
        float const spread = spreadAnchor ? member->GetDistance(*spreadAnchor) : gap;
        bool const stray = spread > maxSpread || (maxTankGap > 0.0f && gap > maxTankGap);
        if (stray && gap > farthest)
            farthest = gap;
    }
    return farthest;
}

bool DcPartyState::IsAnyPartyMemberLooting(Player* bot)
{
    if (!bot)
        return false;
    Group* group = bot->GetGroup();
    if (!group)
        return false;  // Solo tank — no followers to wait on.

    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->GetSource();
        if (!member || member == bot)
            continue;
        if (!member->IsAlive())
            continue;
        if (!DcSameInstance(member, bot))
            continue;

        // Only bot members loot under our coordination; a real player has no
        // PlayerbotAI, so we can't read their loot intent and don't wait on it.
        PlayerbotAI* memberAI = GET_PLAYERBOT_AI(member);
        if (!memberAI)
            continue;

        AiObjectContext* memberCtx = memberAI->GetAiObjectContext();
        if (memberCtx->GetValue<bool>(DcKey::Stock::CanLoot)->Get() ||
            memberCtx->GetValue<bool>(DcKey::Stock::HasAvailableLoot)->Get())
            return true;
    }
    return false;
}
namespace
{
    std::string DescribeNotReadyImpl(Player* bot, float minHpPct, float minMpPct,
                                     float maxSpread, Position const* spreadAnchor,
                                     float maxTankGap, DcRestFloorDecision::Risk const* risk,
                                     bool waiveDamageMana, bool ordered,
                                     std::uint32_t waitedMs);
}

namespace
{
    // One look at a healer: what is visibly taking it out, or about to. Reads only
    // state the core exposes; DcPartyWaitDecision::ClassifyLeftCause orders it.
    DcPartyWaitDecision::LeftCause ClassifyHealerLeft(Player* member)
    {
        DcPartyWaitDecision::HealerSample sample;
        sample.claimedByFill = DcPoolBots::IsClaimedByFill(member->GetGUID());
        sample.deadOrGhost = !member->IsAlive() || member->HasPlayerFlag(PLAYER_FLAGS_GHOST);
        sample.teleporting = member->IsBeingTeleported();

        Spell* cast = member->GetCurrentSpell(CURRENT_GENERIC_SPELL);
        if (!cast)
            cast = member->GetCurrentSpell(CURRENT_CHANNELED_SPELL);
        if (cast && cast->GetSpellInfo())
        {
            constexpr std::uint32_t kHearthstoneSpell = 8690;
            SpellInfo const* const info = cast->GetSpellInfo();
            if (info->Id == kHearthstoneSpell)
                sample.castingHearth = true;
            else if (info->HasEffect(SPELL_EFFECT_TELEPORT_UNITS))
                sample.teleporting = true;
        }
        return DcPartyWaitDecision::ClassifyLeftCause(sample);
    }
}

DcPartyState::PartyPresence DcPartyState::GetPartyPresence(Player* bot)
{
    PartyPresence out;
    if (!bot)
        return out;

    // The leader itself is always present by definition; count it first so a solo
    // tank (no group) reports a consistent 1/1 rather than 0/0.
    if (bot->IsAlive())
    {
        ++out.presentAlive;
        ++out.rosterAlive;
        out.soleLivingMember = bot;
        if (PlayerbotAI::IsHeal(bot))
        {
            out.presentHasHealer = true;
            out.rosterHasHealer = true;
        }
    }
    else if (bot->IsInWorld())
    {
        ++out.rosterDead;
    }

    Group* group = bot->GetGroup();
    if (!group)
        return out;

    // Keep the reason line short, exactly like DescribePartyNotReady.
    constexpr size_t MAX_NAMED = 3;
    std::vector<std::string> absent;
    size_t extra = 0;

    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->GetSource();
        if (!member || member == bot)
            continue;
        if (!member->IsInWorld())
            continue;
        if (!member->IsAlive())
        {
            // AI-REVIEW 2026-11-11 [deepseek-v4.1-flash (opencode-go)] DC121-E1:
            // Corpse presence is separate from the unchanged living roster.
            // AI-REVIEW 2026-11-11 [Codex/in-process/independent-review] DC121-REV-003:
            // Released ghosts remain known dead; offline members stay unknown.
            ++out.rosterDead;
            if (out.healerCause == DcPartyWaitDecision::LeftCause::Unknown &&
                PlayerbotAI::IsHeal(member))
                out.healerCause = ClassifyHealerLeft(member);
            continue;
        }

        ++out.rosterAlive;
        out.soleLivingMember = out.rosterAlive == 1 ? member : nullptr;
        bool const heals = PlayerbotAI::IsHeal(member);
        if (heals)
        {
            out.rosterHasHealer = true;
            if (out.healerCause == DcPartyWaitDecision::LeftCause::Unknown)
                out.healerCause = ClassifyHealerLeft(member);
        }

        // The one test that matters, and the one the readiness gate now uses:
        // the same Map OBJECT, not merely the same map id. See DcSameInstance.h.
        if (DcSameInstance(member, bot))
        {
            ++out.presentAlive;
            if (heals)
                out.presentHasHealer = true;
            continue;
        }

        if (absent.size() < MAX_NAMED)
            absent.push_back(member->GetName());
        else
            ++extra;
    }

    for (size_t i = 0; i < absent.size(); ++i)
    {
        if (i)
            out.absentNames += ", ";
        out.absentNames += absent[i];
    }
    if (extra)
        out.absentNames += " +" + std::to_string(extra) + " more";

    return out;
}
std::string DcPartyState::DescribePartyNotReady(Player* bot,
                                                    float minHpPct, float minMpPct,
                                                    float maxSpread,
                                                    Position const* spreadAnchor,
                                                    float maxTankGap)
{
    return DescribeNotReadyImpl(bot, minHpPct, minMpPct, maxSpread, spreadAnchor, maxTankGap,
                                nullptr, false, false, 0);
}

std::string DcPartyState::DescribePartyNotReady(Player* bot, RestGate const& rest,
                                                float maxSpread, Position const* spreadAnchor,
                                                float maxTankGap)
{
    return DescribeNotReadyImpl(bot, rest.minHp, rest.minMp, maxSpread, spreadAnchor, maxTankGap,
                                (rest.scaled || rest.ordered) ? &rest.risk : nullptr, rest.waiveDamageMana,
                                rest.ordered, rest.waitedMs);
}

namespace
{
std::string DescribeNotReadyImpl(Player* bot, float minHpPct, float minMpPct,
                                 float maxSpread, Position const* spreadAnchor,
                                 float maxTankGap, DcRestFloorDecision::Risk const* risk,
                                 bool waiveDamageMana, bool ordered, std::uint32_t waitedMs)
{
    if (!bot)
        return "";
    Group* group = bot->GetGroup();
    if (!group)
        return "";  // Solo tank — nobody to wait on.

    // Keep the addon line short: name a few members, then collapse the rest.
    constexpr size_t MAX_NAMED = 3;
    std::vector<std::string> parts;
    size_t extra = 0;

    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->GetSource();
        if (!member)
            continue;
        if (!DcSameInstance(member, bot))
            continue;   // a member in another instance can never satisfy this gate
        if (member->isDead())
            continue;  // Dead members are the rez recovery's to report, not a
                       // readiness reason (mirrors IsPartyReady's skip).

        // Mirror IsPartyReady's checks, but record the limiting reason. Order
        // matters only for which single reason we surface first; distance reads
        // most intuitively, then health, then mana.
        std::string reason;
        if (member != bot &&
            ((spreadAnchor ? member->GetDistance(*spreadAnchor)
                           : bot->GetDistance(member)) > maxSpread ||
             (maxTankGap > 0.0f && bot->GetDistance(member) > maxTankGap)))
            reason = "out of range";
        else
        {
            float hpFloor = minHpPct;
            float mpFloor = minMpPct;
            if (risk)
            {
                DcRestFloorDecision::Floors const f =
                    ScaledFloors(member, minHpPct, minMpPct, *risk, waiveDamageMana, ordered,
                                 waitedMs);
                hpFloor = f.hp;
                mpFloor = f.mp;
            }
            if (member->GetHealthPct() < hpFloor)
                reason = "low HP";
            else if (DcPartyState::GatesOnMana(member))
            {
                uint32 const maxMp = member->GetMaxPower(POWER_MANA);
                if (maxMp > 0)
                {
                    float const mpPct =
                        100.0f * float(member->GetPower(POWER_MANA)) / float(maxMp);
                    if (mpPct < mpFloor)
                        reason = DcPartyState::HasUsableDrink(member) ? "low mana"
                                                                      : "low mana, no drink";
                }
            }
        }

        if (reason.empty())
            continue;  // This member is ready — not blocking.

        if (parts.size() < MAX_NAMED)
            parts.push_back(member->GetName() + " (" + reason + ")");
        else
            ++extra;
    }

    if (parts.empty())
        return "";

    std::string out = "Waiting on ";
    for (size_t i = 0; i < parts.size(); ++i)
    {
        if (i)
            out += ", ";
        out += parts[i];
    }
    if (extra)
        out += " +" + std::to_string(extra) + " more";
    return out;
}
}  // namespace
std::string DcPartyState::DescribePartyLooting(Player* bot)
{
    if (!bot)
        return "";
    Group* group = bot->GetGroup();
    if (!group)
        return "";

    constexpr size_t MAX_NAMED = 1;
    std::vector<std::string> names;
    size_t extra = 0;

    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->GetSource();
        if (!member || member == bot)
            continue;
        if (!member->IsAlive())
            continue;
        if (!DcSameInstance(member, bot))
            continue;

        PlayerbotAI* memberAI = GET_PLAYERBOT_AI(member);
        if (!memberAI)
            continue;  // Real player — we don't drive or wait on their loot.

        AiObjectContext* memberCtx = memberAI->GetAiObjectContext();
        if (!memberCtx->GetValue<bool>(DcKey::Stock::CanLoot)->Get() &&
            !memberCtx->GetValue<bool>(DcKey::Stock::HasAvailableLoot)->Get())
            continue;

        if (names.size() < MAX_NAMED)
            names.push_back(member->GetName());
        else
            ++extra;
    }

    if (names.empty())
        return "";

    std::string out;
    for (size_t i = 0; i < names.size(); ++i)
    {
        if (i)
            out += ", ";
        out += names[i];
    }
    if (extra)
        out += " +" + std::to_string(extra) + " more";
    out += " looting";
    return out;
}
