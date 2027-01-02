/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#ifndef _DC_PARTY_STATE_H
#define _DC_PARTY_STATE_H

#include <cstdint>
#include <string>
#include <vector>

#include "DcPartyWaitDecision.h"
#include "ObjectGuid.h"
#include "DcRestFloorDecision.h"

class AiObjectContext;
class Player;
struct Position;
struct DcRunState;

class DcPartyState
{
public:
    // The HP/mana percentages the between-pulls rest gate (IsPartyReady) holds
    // for. These default to mod-playerbots' own drink/eat stop thresholds
    // (Playerbots.AlmostFullHealth / Playerbots.HighMana): a stock bot only eats
    // back up to AlmostFullHealth and drinks back up to HighMana, then stops, so
    // we clamp the gate to those targets to keep it reachable by resting alone.
    //
    // When the run sets DungeonClear.RestHealthPct / RestManaPct (> 0) the group
    // overrides those targets for this run: the gate uses the override directly
    // (the matching DungeonClearNeeds{Eat,Drink} triggers make bots eat/drink up
    // to it, so even a target above the playerbots stop value is reachable). The
    // `bot` resolves the run owner for the override lookup; pass any member.
    // See the README's "mod-playerbots interaction" section.
    static float RestMinHpPct(Player* bot = nullptr);

    static float RestMinMpPct(Player* bot = nullptr);

    // Returns true when the party has caught up and recovered enough to pull again:
    //  - every living party member on the bot's map has HP% >= minHpPct,
    //  - every living mana-using party member has mana% >= minMpPct,
    //  - every living member is within maxSpread yards of the bot — or of
    //    *spreadAnchor when given (pull mode measures against the camp the party
    //    is held at, since it is not allowed to stand near the tank there),
    //  - and, when maxTankGap > 0, every living member is ALSO within maxTankGap
    //    yards of the bot itself. Absolute backstop for the anchored case: a camp
    //    gone stale right where the party stands satisfies the anchored spread
    //    forever while the tank glides away unchecked (the scout-runaway gap).
    //    Sized generously (spread + the largest legitimate camp standoff) so it
    //    never trips in healthy pull states — see GetSpreadGate.
    // Dead members are not blocking — the party-died trigger handles them.
    // Callers pass RestMinHpPct()/RestMinMpPct() for the recovery thresholds.
    static bool IsPartyReady(Player* bot, float minHpPct, float minMpPct, float maxSpread,
                             Position const* spreadAnchor = nullptr,
                             float maxTankGap = 0.0f);

    // The effective inputs of the between-pulls spread check for `bot` right now:
    // the live PartyMaxSpread (waived to "infinite" while a pull maneuver is
    // actually HOLDING the party at camp, Forming/Advancing/Returning) and, in
    // pull mode with a camp stamped, the camp the spread is measured against
    // instead of the tank. ONE body shared by the gate (IsBetweenPullsReady) and
    // the status panel so the panel can never report a different wait than the
    // gate enforces.
    //
    // Why the camp anchor exists: in pull mode the party is PINNED at the camp by
    // hold-at-camp even between maneuvers (phase Idle) — it never closes on the
    // tank. A catch-up check measured against the tank then deadlocks the run
    // whenever the camp standoff (PullSetback, safe-camp/LOS extensions up to
    // PullMaxDrag) reaches PartyMaxSpread: the gate can't pass, so the pull
    // trigger never fires, so the camp never advances, so the party never gets
    // any closer — tank and party wait on each other forever. "Caught up" in
    // pull mode means "set at the camp they were told to hold", so the spread is
    // anchored there. The anchor points into the bot's pull-context value
    // (stable storage); treat it as valid for the current tick only.
    // maxTankGap is the camp-anchored backstop described on IsPartyReady: set
    // (> 0) only alongside the camp anchor, to PartyMaxSpread + the largest
    // standoff a live camp may legitimately sit behind the tank
    // (max(PullSetback, PullMaxDrag)). A correctly-trailing camp keeps every
    // member inside it by construction; only a stale camp (the runaway) trips it.
    struct SpreadGate
    {
        float maxSpread = 0.0f;
        Position const* anchor = nullptr;  // nullptr = measure against the bot (tank)
        float maxTankGap = 0.0f;           // 0 = no absolute tank cap
    };
    static SpreadGate GetSpreadGate(Player* bot, AiObjectContext* context);

    // The max spread the LEADER's advance gate is enforcing right now, for a
    // FOLLOWER that needs to position itself inside it.
    //
    // Exists because "the spread the tank will accept" is NOT the PartyMaxSpread
    // setting. GetSpreadGate overrides it — waived while a maneuver holds, and
    // tightened on a sealed-encounter final approach — and a follower that clamps its
    // own standoff against the raw setting can be ordered to stand outside the gate
    // the tank is actually waiting on. That is a mutual deadlock: the tank will not
    // advance until the party closes, and the party will not close because its own
    // rule says the distance it is holding is fine.
    //
    // Live (tr-20260803-134213-2): both trash stages retired cleanly, then the run
    // hung for three minutes on the walk to Selin. The tank logged "advance yielding:
    // party not ready — waiting on Emandy, Toogo, Ushkuk (out of range)" 365+ times
    // while the followers logged "scout-lag: holding at trail point (18.2yd behind
    // tank, lag 15.0)" — the sealed clump had tightened the gate to 10yd, and the
    // scout lag was still clamping against the 25yd setting. Neither side was wrong
    // on its own terms.
    //
    // Falls back to the bot's own setting when there is no resolvable leader.
    static float LeaderEffectiveMaxSpread(Player* bot);

    // The LEADER's live gate WHOLE — radius and anchor together — for a caller
    // that has to know which ORIGIN the radius was sized for.
    //
    // LeaderEffectiveMaxSpread hands back the radius alone, which is all a
    // follower clamping its own standoff needs (it is positioning relative to
    // the tank either way). A caller that measures from a DIFFERENT origin than
    // the gate does cannot use a bare radius safely: in pull mode the gate is
    // camp-anchored, so comparing a tank-relative distance against it mixes two
    // frames. DcStrandedRecovery measures from the tank and needs exactly this
    // distinction — see DcStrandedDecision::RescueSpread.
    //
    // Falls back to the bot's own setting, tank-anchored, when there is no
    // resolvable bot leader (a real-player leader runs no DC gate to be inside
    // of, and a dead tank leaves FindLeaderTank empty).
    static SpreadGate LeaderGate(Player* bot);

    // The HP/mana floors the between-pulls gate is ACTUALLY enforcing for `bot`
    // right now. ONE body shared by the gate and every "waiting on…" line, the
    // same way GetSpreadGate is shared, so the panel can never name a wait the
    // gate is not holding for.
    //
    // Both floors drop to 0 (spread-only readiness) in two cases:
    //   * Smart Rest is on — its party latch owns recovery, not these floors.
    //   * The party is PHANTOM-FLAGGED (DcCombatFlag::IsPhantomFlag): flagged in
    //     combat with nothing fighting it. Eating and drinking both require being
    //     out of combat, so HP and mana cannot come back and the floors can never
    //     be met — the gate would hold the party exactly where it stands, forever.
    //     Inside a DAMAGE aura that is not a stall but a death sentence: Arcatraz
    //     heroic, run tr-20260801-194932-20, the tank parked in an Eredar
    //     Deathbringer's 45yd Unholy Aura waiting on mana that could never come
    //     back, taking 750 every 2s the whole time. Waiving the floors lets
    //     Advance move the party OUT, which is the only thing that ends the flag.
    struct RestGate
    {
        float minHp = 0.0f;
        float minMp = 0.0f;
        // Risk scaling (DcRestFloorDecision). `scaled` is true only when minHp /
        // minMp are the STOCK floors: an operator's RestHealthPct / RestManaPct
        // (or the raid muster's push to 100) is a command and is held verbatim.
        // When scaled, the gate holds each member to the floor the kernel gives
        // its role at `risk` instead of one number for everybody.
        bool scaled = false;
        DcRestFloorDecision::Risk risk = DcRestFloorDecision::Risk::Hard;
        // Scaled gates only: damage dealers have no mana floor while the run's
        // waiver lasts (see WaiveDamageMana). Never set for an operator's floors.
        bool waiveDamageMana = false;
        // The floors are an operator's RestManaPct / RestHealthPct, held verbatim
        // but for a member with no usable drink (DcRestFloorDecision::Member::
        // ordered). Never set with `scaled`, nor for the raid muster's push.
        bool ordered = false;
        // How long the current between-pulls wait has run (0 when not waiting).
        // The no-drink damage dealer's bound reads it (mod-dungeon-clear#113).
        std::uint32_t waitedMs = 0;
    };

    // The leader's pull governor holds a pack as too big for a raid that is not ready.
    // `context` is the leader's.
    static bool RaidSizeHold(Player* bot, AiObjectContext* context);

    // The bar `member` rests up to while that hold stands, mana or health; 0 without a
    // hold, and for the mana of a member that does not wait on mana.
    static float RaidSizeHoldBar(Player* member, Player* leader, bool mana);

    // Whether `member` holds a drink it is old enough to use. A member with no
    // PlayerbotAI is a real player, whose client drinks, so the answer is yes.
    // Shared by the gate's floors and the needs-drink trigger so both agree.
    static bool HasUsableDrink(Player* member);
    static RestGate GetRestGate(Player* bot, AiObjectContext* context);

    // The damage-mana waiver (issue 102). When the between-pulls wait reaches its
    // ceiling held by nothing but damage dealers' mana, the run goes on instead of
    // ending, and for DC_DAMAGE_MANA_WAIVER_MS the scaled gate gives damage
    // dealers no mana floor, so the next pulls are not held for it either. When
    // it lapses the ordinary floors return and a later wait regenerates them.
    static bool DamageManaWaived(DcRunState const& run, std::uint32_t nowMs);
    static void WaiveDamageMana(DcRunState& run, std::uint32_t nowMs);

    // The straggler waiver (mod-dungeon-clear#144). When the between-pulls wait
    // reaches its ceiling held only by living members lagging within sight of the
    // tank, the run goes on instead of ending, and for DC_STRAGGLER_WAIVER_MS
    // GetSpreadGate measures members against the tank within kRegroupMaxYards, so
    // the lagging member neither holds the next pulls nor is left unbounded: a
    // member past that range holds the gate as before.
    static bool StragglerWaived(DcRunState const& run, std::uint32_t nowMs);
    static void WaiveStragglers(DcRunState& run, std::uint32_t nowMs);

    // The living bot healers in the leader's instance farther than kRegroupMaxYards
    // from it, and how many living healers there are in all.
    struct FarHealers
    {
        std::vector<ObjectGuid> guids;
        std::string names;
        std::uint32_t livingHealers = 0;
    };
    static FarHealers FindFarHealers(Player* bot);

    // IsPartyReady / DescribePartyNotReady against a RestGate: the same walk,
    // with per-member floors when the gate is `scaled`. Every caller that got a
    // RestGate from GetRestGate should ask through these so the gate, the
    // status panel and the "waiting on" line can never name different floors.
    static bool IsPartyReady(Player* bot, RestGate const& rest, float maxSpread,
                             Position const* spreadAnchor = nullptr,
                             float maxTankGap = 0.0f);
    static std::string DescribePartyNotReady(Player* bot, RestGate const& rest,
                                             float maxSpread,
                                             Position const* spreadAnchor = nullptr,
                                             float maxTankGap = 0.0f);

    // Between-pulls gate: party HP/MP recovered (RestMinHpPct/RestMinMpPct) and
    // spread within DungeonClear.PartyMaxSpread — measured per GetSpreadGate
    // (waived mid-maneuver, camp-anchored in pull mode, tank-anchored otherwise).
    //
    // `requireNoLoot` additionally fails the gate while the bot has a corpse to
    // walk to ("has available loot"): the trigger ladder wants that (never start
    // a pull over pending loot), but the advance action must NOT — it handles
    // loot separately in Execute behind a commit-timeout, and folding the loot
    // flag in there would defeat the timeout. One shared body for both sides so
    // they can never drift again (they were two copies, and had).
    static bool IsBetweenPullsReady(Player* bot, AiObjectContext* context, bool requireNoLoot);

    // SCRIPTED-STAGE MUSTER. True to HOLD the plan: a ScriptedPullRegistry stage is
    // due, no stage is in flight yet, the party is short of the muster floors
    // (DC_SCRIPTED_PULL_MUSTER_HP/_MP), and the bounded wait has not run out.
    //
    // Separate from IsBetweenPullsReady rather than folded into it because it must
    // bind in BOTH of that gate's branches — the Smart Rest branch deliberately
    // passes 0/0 floors and hands recovery to its latch — and because it carries a
    // clock, which a readiness predicate should not. Mutates the latch on the
    // leader's DcPullContext::scriptedMusterSince; call once per tick from the
    // pull trigger. False (and the latch cleared) whenever no stage is due, so
    // every dungeon without a plan pays one memoised registry lookup.
    //
    // See DungeonClearMath::ShouldMusterForScriptedStage for the wait contract and
    // ScriptedPullRegistry.h's muster block for why the floors are what they are.
    static bool IsScriptedStageMustering(Player* bot, AiObjectContext* context);

    // READ-ONLY view of the muster latch for the leader's OTHER driving rungs
    // (advance, blocking-trash). True while a muster is actively holding: latch
    // armed and inside the budget. The muster only stood the PULL trigger down —
    // the ordinary floors are lower than the muster floors, so advance stayed
    // green in the gap and walked the tank into the very room the stage was about
    // to pull (tp-20260806-212646-1: 32 unplanned rotunda pulls, 19 run-fatal).
    // Never mutates and never logs: IsScriptedStageMustering owns the latch and
    // its two log edges, and the pull trigger stays its single caller.
    static bool IsScriptedMusterHolding(Player* bot, AiObjectContext* context);

    // Any dead group member on the bot's map. IsPartyReady deliberately skips
    // the dead (rez recovery holds the run); the scripted-stage muster must NOT
    // — when recovery is not pending (no viable rezzer, or the death is one tick
    // old), "topped up" over a corpse armed stages short-handed within 10s of a
    // death. Bounded by the muster budget, so an unrecoverable death cannot
    // deadlock the run through this.
    static bool HasDeadSameMapMember(Player* bot);

    // Count of living bot members on the bot's map that are out of spread of the
    // tank - the strays the stranded rescue would teleport. Mirrors the spread
    // check in IsPartyReady / DescribePartyNotReady: same Map object, alive, bot,
    // and distance beyond maxSpread (or maxTankGap when set). When
    // withinYardsOfTank > 0, only the strays that are at most that far from the
    // tank count (the regroup rung's "lagging, not stuck").
    static std::uint32_t OutOfRangeMemberCount(Player* bot, float maxSpread,
                                               Position const* spreadAnchor = nullptr,
                                               float maxTankGap = 0.0f,
                                               float withinYardsOfTank = 0.0f);

    // The gap to the tank of the farthest of those same strays (living bot
    // members on the bot's map out of the gate's range), or -1 when there are
    // none. The between-pulls wait samples it every tick to tell a member walking
    // in from one standing still (DcPartyWaitDecision::ClosingTracker), and names
    // it in its give-up line.
    static float FarthestStrayGap(Player* bot, float maxSpread,
                                  Position const* spreadAnchor = nullptr,
                                  float maxTankGap = 0.0f);

    // Returns true if any LIVING bot party member on the bot's map (excluding
    // `bot` itself) currently has a corpse it intends to loot — in any phase,
    // walking in (has available loot) or within reach (can loot). Reads each
    // member's own loot values cross-context (same pattern as
    // DungeonClearPartyTankValue); real players (no PlayerbotAI) are skipped
    // since we neither drive nor wait on their looting. Lets the dungeon-clear
    // tank hold its advance after a pull until the whole party has finished
    // looting; the caller bounds the wait with a commit-timeout.
    static bool IsAnyPartyMemberLooting(Player* bot);

    // Who is actually IN this run, versus who is merely still in the group.
    //
    // The between-pulls gate only counts members sharing the leader's Map (see
    // DcSameInstance.h), which is what makes a member who left the instance stop
    // holding the tank. That is the right readiness answer and the wrong roster
    // answer: continuing is only correct while what is left can still clear the
    // dungeon. This is the one walk that reports both sides so the give-up rung
    // (DcPartyWaitDecision) can tell "four people, fine" from "no healer, stop".
    //
    // `roster*` counts the group as it stands now, on any map. A member who left
    // the GROUP entirely is not counted anywhere and is invisible to this: the
    // test harness catches that separately, and a human disbanding the party is
    // not a failure the clear engine gets to have an opinion about.
    struct PartyPresence
    {
        std::uint32_t presentAlive = 0;  // living members on the leader's own Map, leader included
        std::uint32_t rosterAlive  = 0;  // living members of the group, any map
        std::uint32_t rosterDead   = 0;  // known in-world dead members, including ghosts on other maps
        Player* soleLivingMember = nullptr;  // non-null only for exactly one known living member
        bool presentHasHealer = false;
        bool rosterHasHealer  = false;
        std::string absentNames;       // comma-joined, capped; "" when nobody is absent
        // What the walk can see of why a healer is out: claimed by a queue fill, a
        // hearthstone or teleport in flight, or dead and released. Unknown when
        // nothing shows. Set on any healer, in the instance or not, so the tracker
        // also learns a cause from the tick BEFORE the healer left. Issue #162.
        DcPartyWaitDecision::LeftCause healerCause = DcPartyWaitDecision::LeftCause::Unknown;
    };
    static PartyPresence GetPartyPresence(Player* bot);

    // Builds a short, human-readable account of who the tank is waiting on to
    // become pull-ready, using the SAME thresholds IsPartyReady is called with
    // (so the description always matches the gate that actually holds the
    // advance). Lists each living on-map member that is too far, low on health,
    // or low on mana, with the limiting reason — e.g. "Bob (low HP), Alice (out
    // of range)". Caps the list so the addon line stays short; extra members
    // collapse to "+N more". Returns "" when the party is ready (nobody to wait
    // on). Used by DcStatusAction to fill the addon "resting" detail.
    static std::string DescribePartyNotReady(Player* bot,
                                             float minHpPct, float minMpPct,
                                             float maxSpread,
                                             Position const* spreadAnchor = nullptr,
                                             float maxTankGap = 0.0f);

    // Names the living bot party members currently looting (walking to or
    // standing on a corpse), comma-joined and capped like DescribePartyNotReady.
    // Returns "" when only the tank itself is looting / nobody is. Used to fill
    // the addon "looting" detail so the player can see who is holding up the
    // advance.
    static std::string DescribePartyLooting(Player* bot);

    // ---- roles and power, read the same way by the gate and the pull verdict ---

    // True when `member` holds the healer seat of its group: the group's
    // dungeon-finder role for it carries the healer bit (the guild run queues
    // each member with its seat as its role).
    static bool IsSeatedHealer(Player* member);

    // The role the rest floors hold `member` to: a tank strategy, else the
    // healer seat or a heal strategy, else damage.
    static DcRestFloorDecision::Role RoleOf(Player* member);

    // Whether `member`'s mana is a reason to wait (DcRestFloorDecision::
    // GatesOnMana over its CURRENT power type and form): warriors, rogues and a
    // druid tank in any form never; a shapeshifted druid healer yes.
    static bool GatesOnMana(Player* member);

    // The mana percent of the party's healer (DcRestFloorDecision::HealerManaPct):
    // the seated healer, else a heal-strategy member, the lowest among several.
    // Negative when there is none on `bot`'s map.
    static float HealerManaPct(Player* bot);
};

#endif  // _DC_PARTY_STATE_H
