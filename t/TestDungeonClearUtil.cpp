/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license, you may redistribute it
 * and/or modify it under version 3 of the License, or (at your option), any later version.
 */

#include "gtest/gtest.h"
#include "DungeonClearUtil.h"
#include "Ai/Dungeon/DungeonClear/Util/DcCommandParam.h"
#include "Ai/Dungeon/DungeonClear/Util/DcDoorIndex.h"
#include "Ai/Dungeon/DungeonClear/Util/DcEncounterChests.h"
#include "Ai/Dungeon/DungeonClear/Util/DcTickMemo.h"
#include "PlayerbotAIConfig.h"
#include "Player.h"
#include "Util/DcPlayerbotsConfig.h"
#include "WorldSession.h"
#include "ObjectGuid.h"
#include "Group.h"
#include "PlayerbotAI.h"
#include "AiObjectContext.h"
#include "Engine.h"
#include "Value.h"
#include "World.h"
#include "WorldMock.h"
#include "Ai/Dungeon/DungeonClear/DcApproachState.h"
#include "Ai/Dungeon/DungeonClear/DcRunState.h"
#include "Ai/Dungeon/DungeonClear/Util/DcPartyState.h"
#include "Ai/Dungeon/DungeonClear/Util/DcNoKillDecision.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRezRecovery.h"
#include "Ai/Dungeon/DungeonClear/Util/DungeonClearTuning.h"
#include "Ai/Dungeon/DungeonClear/Util/DcRun.h"
#include "Ai/Dungeon/DungeonClear/Data/DungeonBossInfo.h"
#include "ScriptMgr.h"
#include "ScriptDefines/MiscScript.h"
#include "ScriptDefines/PlayerScript.h"
#include "ScriptDefines/WorldObjectScript.h"
#include "ScriptDefines/UnitScript.h"
#include "ScriptDefines/AllCommandScript.h"
#include "ScriptDefines/GroupScript.h"
#include "ScriptDefines/GlobalScript.h"
#include "ScriptDefines/AllMapScript.h"
#include "TestMap.h"
#include "Ai/Dungeon/DungeonClear/Util/DcPlayerbotCompat.h"
#include "Ai/Dungeon/DungeonClear/Action/DcActionShared.h"
#include "Ai/Dungeon/DungeonClear/Util/ChunkedPathfinder.h"
#include "Ai/Dungeon/DungeonClear/Util/DungeonPathFollower.h"
#include "DcSourceScan.h"
#include <map>

// The fork core's IWorld declares AddQueryHolderCallback as a pure virtual the
// core's WorldMock does not implement; the new core moved it off IWorld. So the
// override exists only where the base still declares it.
template <typename Base, bool = DcPlayerbotCompat::kWorldHasQueryHolderCallback>
class DungeonClearWorldMockBase : public Base
{
};

template <typename Base>
class DungeonClearWorldMockBase<Base, true> : public Base
{
public:
    MOCK_METHOD(SQLQueryHolderCallback&, AddQueryHolderCallback, (SQLQueryHolderCallback&& callback), (override));
};

class DungeonClearWorldMock : public DungeonClearWorldMockBase<WorldMock>
{
};

class DungeonClearTestBase : public ::testing::Test
{
protected:
    static void EnsureScriptRegistriesInitialized()
    {
        static bool initialized = false;
        if (!initialized)
        {
            ScriptRegistry<MiscScript>::InitEnabledHooksIfNeeded(MISCHOOK_END);
            ScriptRegistry<WorldObjectScript>::InitEnabledHooksIfNeeded(WORLDOBJECTHOOK_END);
            ScriptRegistry<UnitScript>::InitEnabledHooksIfNeeded(UNITHOOK_END);
            ScriptRegistry<PlayerScript>::InitEnabledHooksIfNeeded(PLAYERHOOK_END);
            ScriptRegistry<CommandSC>::InitEnabledHooksIfNeeded(ALLCOMMANDHOOK_END);
            ScriptRegistry<GroupScript>::InitEnabledHooksIfNeeded(GROUPHOOK_END);
            ScriptRegistry<GlobalScript>::InitEnabledHooksIfNeeded(GLOBALHOOK_END);
            ScriptRegistry<AllMapScript>::InitEnabledHooksIfNeeded(ALLMAPHOOK_END);
            initialized = true;
        }
    }

    void SetUp() override
    {
        EnsureScriptRegistriesInitialized();
        TestMap::EnsureDBC();
        testMap = new TestMap();

        originalWorld = sWorld.release();
        worldMock = new ::testing::NiceMock<DungeonClearWorldMock>();
        sWorld.reset(worldMock);

        static std::string emptyString;
        ON_CALL(*worldMock, GetDataPath()).WillByDefault(::testing::ReturnRef(emptyString));
        ON_CALL(*worldMock, GetRealmName()).WillByDefault(::testing::ReturnRef(emptyString));
        ON_CALL(*worldMock, GetDefaultDbcLocale()).WillByDefault(::testing::Return(LOCALE_enUS));
        ON_CALL(*worldMock, getRate(::testing::_)).WillByDefault(::testing::Return(1.0f));
        ON_CALL(*worldMock, getBoolConfig(::testing::_)).WillByDefault(::testing::Return(false));
        ON_CALL(*worldMock, getIntConfig(::testing::_)).WillByDefault(::testing::Return(0));
        ON_CALL(*worldMock, getFloatConfig(::testing::_)).WillByDefault(::testing::Return(0.0f));
        ON_CALL(*worldMock, GetPlayerSecurityLimit()).WillByDefault(::testing::Return(SEC_PLAYER));
    }

    void TearDown() override
    {
        delete testMap;
        testMap = nullptr;

        IWorld* currentWorld = sWorld.release();
        delete currentWorld;
        worldMock = nullptr;

        sWorld.reset(originalWorld);
        originalWorld = nullptr;
    }

    IWorld* originalWorld = nullptr;
    ::testing::NiceMock<DungeonClearWorldMock>* worldMock = nullptr;
    TestMap* testMap = nullptr;
};

namespace
{
class TestPlayer : public Player
{
public:
    using Player::Player;

    void UpdateObjectVisibility(bool /*forced*/ = true, bool /*fromUpdate*/ = false) override { }

    void ForceInitValues(ObjectGuid::LowType guidLow = 1)
    {
        Object::_Create(guidLow, uint32(0), HighGuid::Player);
    }

    void SetTestMap(Map* map)
    {
        WorldObject::SetMap(map);
    }

    // Put this player on a DIFFERENT Map object (another copy of the same
    // dungeon). SetMap refuses a second map without a ResetMap first.
    void MoveToTestMap(Map* map)
    {
        WorldObject::ResetMap();
        WorldObject::SetMap(map);
    }

    // A groupmate standing on the leader's map is always in the world, and the
    // party walks (DcSameInstance) refuse one that is not: WorldObject::GetMap
    // asserts on a player mid-removal. Flip only Object's own flag here; the
    // full Player::AddToWorld would register with the map grid, which the test
    // map does not have. Call it after the scenario's value writes: a value
    // write while in world queues an update on the map.
    void SetTestInWorld(bool inWorld)
    {
        if (inWorld)
            Object::AddToWorld();
        else
            Object::RemoveFromWorld();
    }
};

template <class T>
class ManualSetRefValue : public UntypedValue, public Value<T&>
{
public:
    ManualSetRefValue(PlayerbotAI* botAI, T defaultValue, std::string const name = "value")
        : UntypedValue(botAI, name), value(defaultValue), defaultValue(defaultValue)
    {
    }

    virtual ~ManualSetRefValue() {}

    T& Get() override { return value; }
    T& LazyGet() override { return value; }
    T& RefGet() override { return value; }
    void Set(T& val) override { value = val; }
    void Update() override {}
    void Reset() override { value = defaultValue; }

protected:
    T value;
    T defaultValue;
};

class MockAiObjectContext : public AiObjectContext
{
public:
    MockAiObjectContext() : AiObjectContext(nullptr), ai(nullptr) {}

    ~MockAiObjectContext() override
    {
        for (auto const& kv : values)
            delete kv.second;
    }

    void SetAI(PlayerbotAI* ai)
    {
        this->ai = ai;
    }

    // No actions in tests: a specific action the code under test fires (for
    // example "dc status") resolves to unknown instead of a real action.
    Action* GetAction(std::string const /*name*/) override { return nullptr; }

    UntypedValue* GetUntypedValue(std::string const name) override
    {
        auto it = values.find(name);
        if (it != values.end())
            return it->second;
        return nullptr;
    }

    template <class T>
    void SetValue(std::string const& name, T val)
    {
        auto it = values.find(name);
        if (it != values.end())
        {
            delete it->second;
        }
        values[name] = new ManualSetValue<T>(ai, val, name);
    }

    template <class T>
    void SetRefValue(std::string const& name, T val)
    {
        auto it = values.find(name);
        if (it != values.end())
        {
            delete it->second;
        }
        values[name] = new ManualSetRefValue<T>(ai, val, name);
    }

private:
    std::unordered_map<std::string, UntypedValue*> values;
    PlayerbotAI* ai;
};

class MockPlayerbotAI : public PlayerbotAI
{
public:
    MockPlayerbotAI(Player* bot, AiObjectContext* ctx)
    {
        this->bot = bot;
        this->aiObjectContext = ctx;
        // PlayerbotAI::DoSpecificAction calls engines[i]->ExecuteAction with no
        // null check, and DisableDungeonClear ends with DoSpecificAction("dc
        // status"). Bare engines over the mock context resolve every action to
        // unknown (MockAiObjectContext::GetAction returns null), so the call is
        // a no-op here instead of a null dereference. ~PlayerbotAI deletes them.
        for (uint8 i = 0; i < BOT_STATE_MAX; ++i)
            this->engines[i] = new Engine(this, ctx);
    }
};


class DungeonClearUtilTest : public DungeonClearTestBase
{
protected:
    void SetUp() override
    {
        DungeonClearTestBase::SetUp();
        // Setup a minimal player session
        session = new WorldSession(1, "test", 0, nullptr, SEC_PLAYER, EXPANSION_WRATH_OF_THE_LICH_KING,
            0, LOCALE_enUS, 0, false, false, 0);
        session->InitRBACDataForTest();

        player = new TestPlayer(session);
        player->ForceInitValues();
        player->SetTestMap(testMap);
        session->SetPlayer(player);
        player->SetSession(session);
    }

    void TearDown() override
    {
        // Intentional leak of session and player to bypass database dependencies in destructors.
        session = nullptr;
        player = nullptr;
        DungeonClearTestBase::TearDown();
    }

    WorldSession* session = nullptr;
    TestPlayer* player = nullptr;
};

// Test clamping of RestMinHpPct based on almostFullHealth config
TEST_F(DungeonClearUtilTest, RestMinHpPctClamping)
{
    uint32 originalValue = DcPbConfig::AlmostFullHealth();

    // Below ceiling (90.0) -> should return the configured value
    DcPbConfig::AlmostFullHealth() = 80;
    EXPECT_FLOAT_EQ(DcPartyState::RestMinHpPct(), 80.0f);

    // Above ceiling (90.0) -> should clamp to 90.0f
    DcPbConfig::AlmostFullHealth() = 95;
    EXPECT_FLOAT_EQ(DcPartyState::RestMinHpPct(), 90.0f);

    // Restore
    DcPbConfig::AlmostFullHealth() = originalValue;
}

// Test clamping of RestMinMpPct based on highMana config
TEST_F(DungeonClearUtilTest, RestMinMpPctClamping)
{
    uint32 originalValue = DcPbConfig::HighMana();

    // Below ceiling (75.0) -> should return the configured value
    DcPbConfig::HighMana() = 60;
    EXPECT_FLOAT_EQ(DcPartyState::RestMinMpPct(), 60.0f);

    // Above ceiling (75.0) -> should clamp to 75.0f
    DcPbConfig::HighMana() = 85;
    EXPECT_FLOAT_EQ(DcPartyState::RestMinMpPct(), 75.0f);

    // Restore
    DcPbConfig::HighMana() = originalValue;
}

// The damage-mana waiver (issue 102) lasts exactly DC_DAMAGE_MANA_WAIVER_MS from
// the moment the between-pulls wait goes on, then the ordinary floors return.
TEST(DcDamageManaWaiver, LastsTheTuningWindowThenLapses)
{
    DcRunState run;
    EXPECT_FALSE(DcPartyState::DamageManaWaived(run, 1000u));

    DcPartyState::WaiveDamageMana(run, 1000u);
    EXPECT_TRUE(DcPartyState::DamageManaWaived(run, 1000u));
    EXPECT_TRUE(DcPartyState::DamageManaWaived(run, 1000u + DC_DAMAGE_MANA_WAIVER_MS - 1u));
    EXPECT_FALSE(DcPartyState::DamageManaWaived(run, 1000u + DC_DAMAGE_MANA_WAIVER_MS));
    EXPECT_FALSE(DcPartyState::DamageManaWaived(run, 1000u + 10u * DC_DAMAGE_MANA_WAIVER_MS));
}

TEST(DcDamageManaWaiver, SurvivesTheMillisecondClockWrapping)
{
    // getMSTime() wraps at 2^32; a waiver granted just before the wrap still
    // runs its full window and still ends.
    DcRunState run;
    uint32 const nearWrap = 0xFFFFFFFFu - 1000u;
    DcPartyState::WaiveDamageMana(run, nearWrap);
    EXPECT_TRUE(DcPartyState::DamageManaWaived(run, nearWrap + 2000u));  // wrapped past 0
    EXPECT_FALSE(DcPartyState::DamageManaWaived(run, nearWrap + DC_DAMAGE_MANA_WAIVER_MS));
}

// Test party readiness and waiting descriptions for a solo player (no group)
TEST_F(DungeonClearUtilTest, SoloPlayerReadyChecks)
{
    // Solo player should always be ready
    EXPECT_TRUE(DcPartyState::IsPartyReady(player, 90.0f, 75.0f, 30.0f));

    // Describing not-ready players or looting players should return empty string for solo
    EXPECT_EQ(DcPartyState::DescribePartyNotReady(player, 90.0f, 75.0f, 30.0f), "");
    EXPECT_EQ(DcPartyState::DescribePartyLooting(player), "");
    EXPECT_FALSE(DcPartyState::IsAnyPartyMemberLooting(player));
}

// Test nullptr robustness for utility methods
TEST_F(DungeonClearUtilTest, NullptrSafetyChecks)
{
    EXPECT_FALSE(DcPartyState::IsPartyReady(nullptr, 90.0f, 75.0f, 30.0f));
    EXPECT_EQ(DcPartyState::DescribePartyNotReady(nullptr, 90.0f, 75.0f, 30.0f), "");
    EXPECT_EQ(DcPartyState::DescribePartyLooting(nullptr), "");
    EXPECT_FALSE(DcPartyState::IsAnyPartyMemberLooting(nullptr));
    EXPECT_FALSE(DcEngageGeometry::IsReachable(nullptr, 0.0f, 0.0f, 0.0f));
    EXPECT_FALSE(DcEngageGeometry::IsLevelReachable(nullptr, nullptr));
    EXPECT_FALSE(DcEngageGeometry::IsDisplayedDead(nullptr));
    EXPECT_EQ(DcTargeting::FindBlockingTrash(nullptr, {}, 10.0f, 1.0f, {}), nullptr);
    EXPECT_EQ(DcTargeting::FindBlockingTrashCorridor(nullptr, {}, 10.0f, 5.0f, {}), nullptr);
}
}

class DungeonClearGroupTest : public DungeonClearTestBase
{
protected:
    void SetUp() override
    {
        DungeonClearTestBase::SetUp();
        // Set up the leader (bot tank)
        session = new WorldSession(1, "leader_sess", 0, nullptr, SEC_PLAYER, EXPANSION_WRATH_OF_THE_LICH_KING,
            0, LOCALE_enUS, 0, false, false, 0);
        session->InitRBACDataForTest();
        player = new TestPlayer(session);
        player->ForceInitValues(1);
        player->SetTestMap(testMap);
        player->SetName("Tank");
        session->SetPlayer(player);
        player->SetSession(session);
        player->SetMapId(1);
        player->Relocate(0.0f, 0.0f, 0.0f);
        player->setDeathState(DeathState::Alive);
        player->SetUInt32Value(UNIT_FIELD_HEALTH, 100);
        player->SetUInt32Value(UNIT_FIELD_MAXHEALTH, 100);
        player->setPowerType(POWER_MANA);
        player->SetMaxPower(POWER_MANA, 100);
        player->SetPower(POWER_MANA, 100);

        // Set up 4 members
        for (int i = 0; i < 4; ++i)
        {
            std::string name = "Member" + std::to_string(i + 1);
            sessions[i] = new WorldSession(2 + i, name.c_str(), 0, nullptr, SEC_PLAYER, EXPANSION_WRATH_OF_THE_LICH_KING,
                0, LOCALE_enUS, 0, false, false, 0);
            sessions[i]->InitRBACDataForTest();
            members[i] = new TestPlayer(sessions[i]);
            members[i]->ForceInitValues(2 + i);
            members[i]->SetTestMap(testMap);
            members[i]->SetName(name);
            sessions[i]->SetPlayer(members[i]);
            members[i]->SetSession(sessions[i]);
            
            // Default to same map, close, alive, full HP, mana-user with full mana
            members[i]->SetMapId(1);
            members[i]->Relocate(1.0f * (i + 1), 0.0f, 0.0f); // within 5yd range
            members[i]->setDeathState(DeathState::Alive);
            members[i]->SetUInt32Value(UNIT_FIELD_HEALTH, 100);
            members[i]->SetUInt32Value(UNIT_FIELD_MAXHEALTH, 100);
            members[i]->setPowerType(POWER_MANA);
            members[i]->SetMaxPower(POWER_MANA, 100);
            members[i]->SetPower(POWER_MANA, 100);
        }

        // Create group and link all. LIFO linking means members will be iterated in reverse order:
        // members[3], members[2], members[1], members[0], player
        group = new Group();
        player->SetGroup(group, 0);
        for (int i = 0; i < 4; ++i)
        {
            members[i]->SetGroup(group, 0);
        }
    }

    void TearDown() override
    {
        LeaveWorld();

        // Delete the group (unlinks members automatically)
        delete group;

        // Intentional leaks of sessions and players to bypass database dependencies in destructors.
        session = nullptr;
        player = nullptr;
        for (int i = 0; i < 4; ++i)
        {
            sessions[i] = nullptr;
            members[i] = nullptr;
        }
        DungeonClearTestBase::TearDown();
    }

    // The whole party enters / leaves the world (see TestPlayer::SetTestInWorld).
    void EnterWorld()
    {
        player->SetTestInWorld(true);
        for (TestPlayer* m : members)
            m->SetTestInWorld(true);
    }

    void LeaveWorld()
    {
        if (player)
            player->SetTestInWorld(false);
        for (TestPlayer* m : members)
            if (m)
                m->SetTestInWorld(false);
    }

    WorldSession* session = nullptr;
    TestPlayer* player = nullptr;

    WorldSession* sessions[4] = { nullptr };
    TestPlayer* members[4] = { nullptr };

    Group* group = nullptr;
};

// 1. Group is completely ready
TEST_F(DungeonClearGroupTest, GroupReadyScenario)
{
    EnterWorld();
    EXPECT_TRUE(DcPartyState::IsPartyReady(player, 90.0f, 75.0f, 30.0f));
    EXPECT_EQ(DcPartyState::DescribePartyNotReady(player, 90.0f, 75.0f, 30.0f), "");
}

// 2. One member has low health
TEST_F(DungeonClearGroupTest, GroupNotReadyHPScenario)
{
    members[0]->SetUInt32Value(UNIT_FIELD_HEALTH, 50); // 50% HP
    EnterWorld();
    EXPECT_FALSE(DcPartyState::IsPartyReady(player, 90.0f, 75.0f, 30.0f));
    EXPECT_EQ(DcPartyState::DescribePartyNotReady(player, 90.0f, 75.0f, 30.0f), "Waiting on Member1 (low HP)");
}

// 3. One member has low mana
TEST_F(DungeonClearGroupTest, GroupNotReadyManaScenario)
{
    members[1]->SetPower(POWER_MANA, 30); // 30% mana
    EnterWorld();
    EXPECT_FALSE(DcPartyState::IsPartyReady(player, 90.0f, 75.0f, 30.0f));
    EXPECT_EQ(DcPartyState::DescribePartyNotReady(player, 90.0f, 75.0f, 30.0f), "Waiting on Member2 (low mana)");
}

// 4. One member is out of range
TEST_F(DungeonClearGroupTest, GroupNotReadyDistanceScenario)
{
    members[2]->Relocate(50.0f, 0.0f, 0.0f); // 50yd away
    EnterWorld();
    EXPECT_FALSE(DcPartyState::IsPartyReady(player, 90.0f, 75.0f, 30.0f));
    EXPECT_EQ(DcPartyState::DescribePartyNotReady(player, 90.0f, 75.0f, 30.0f), "Waiting on Member3 (out of range)");
}

// 5. Multiple members have issues
TEST_F(DungeonClearGroupTest, GroupMultipleIssuesScenario)
{
    members[0]->SetUInt32Value(UNIT_FIELD_HEALTH, 50); // low HP
    members[1]->SetPower(POWER_MANA, 30); // low mana
    members[2]->Relocate(50.0f, 0.0f, 0.0f); // out of range
    EnterWorld();
    EXPECT_FALSE(DcPartyState::IsPartyReady(player, 90.0f, 75.0f, 30.0f));
    
    // GroupReference iterates in LIFO order: Member3, Member2, Member1
    std::string expected = "Waiting on Member3 (out of range), Member2 (low mana), Member1 (low HP)";
    EXPECT_EQ(DcPartyState::DescribePartyNotReady(player, 90.0f, 75.0f, 30.0f), expected);
}

// 6. Max named count limit (collapse to +N more)
TEST_F(DungeonClearGroupTest, GroupCollapseIssuesScenario)
{
    // Make all 4 members not ready
    members[0]->SetUInt32Value(UNIT_FIELD_HEALTH, 50); // low HP
    members[1]->SetPower(POWER_MANA, 30); // low mana
    members[2]->Relocate(50.0f, 0.0f, 0.0f); // out of range
    members[3]->SetUInt32Value(UNIT_FIELD_HEALTH, 50); // low HP
    EnterWorld();
    EXPECT_FALSE(DcPartyState::IsPartyReady(player, 90.0f, 75.0f, 30.0f));
    
    // MAX_NAMED is 3. In LIFO order: Member4, Member3, Member2 are named, and Member1 collapses to "+1 more"
    std::string expected = "Waiting on Member4 (low HP), Member3 (out of range), Member2 (low mana) +1 more";
    EXPECT_EQ(DcPartyState::DescribePartyNotReady(player, 90.0f, 75.0f, 30.0f), expected);
}

// 7. Camp-anchored spread (pull mode): the party is pinned at a camp behind the
// scouting tank, so it can never satisfy a tank-anchored spread once the camp
// standoff reaches PartyMaxSpread — that was the tank-waits/party-held deadlock.
// Anchored at the camp, a party that is set where it was told to hold is ready.
TEST_F(DungeonClearGroupTest, GroupSpreadAnchoredAtCampScenario)
{
    // Tank scouted 50yd ahead of the camp; whole party holds within 3yd of it.
    Position const camp(50.0f, 0.0f, 0.0f);
    for (int i = 0; i < 4; ++i)
        members[i]->Relocate(50.0f + 0.5f * (i + 1), 0.0f, 0.0f);

    EnterWorld();
    // Tank-anchored: every member is ~50yd out -> the old permanent "catch up".
    EXPECT_FALSE(DcPartyState::IsPartyReady(player, 90.0f, 75.0f, 30.0f));

    // Camp-anchored: the party is set at camp -> ready.
    EXPECT_TRUE(DcPartyState::IsPartyReady(player, 90.0f, 75.0f, 30.0f, &camp));
    EXPECT_EQ(DcPartyState::DescribePartyNotReady(player, 90.0f, 75.0f, 30.0f, &camp), "");
}

// 8. Camp-anchored spread still catches a genuine straggler far from the camp.
TEST_F(DungeonClearGroupTest, GroupSpreadAnchoredStragglerScenario)
{
    Position const camp(50.0f, 0.0f, 0.0f);
    for (int i = 0; i < 4; ++i)
        members[i]->Relocate(50.0f + 0.5f * (i + 1), 0.0f, 0.0f);
    members[2]->Relocate(100.0f, 0.0f, 0.0f);  // 50yd past the camp
    EnterWorld();
    EXPECT_FALSE(DcPartyState::IsPartyReady(player, 90.0f, 75.0f, 30.0f, &camp));
    EXPECT_EQ(DcPartyState::DescribePartyNotReady(player, 90.0f, 75.0f, 30.0f, &camp),
              "Waiting on Member3 (out of range)");
}

// 9. Camp-anchored spread with the absolute tank-gap backstop: a camp gone
// stale right where the party stands satisfies the anchored spread forever
// while the tank glides away — the scout-runaway gap. The maxTankGap cap
// catches it; a tank still within the cap stays ready.
TEST_F(DungeonClearGroupTest, GroupSpreadAnchoredStaleCampTankGapScenario)
{
    // Stale camp sitting on the party, tank (player, at origin pre-Relocate)
    // scouted 80yd ahead of everyone.
    Position const camp(1.0f, 0.0f, 0.0f);
    for (int i = 0; i < 4; ++i)
        members[i]->Relocate(1.0f + 0.5f * (i + 1), 0.0f, 0.0f);
    player->Relocate(80.0f, 0.0f, 0.0f);

    EnterWorld();
    // Anchored spread alone: the party is "set at camp" -> passes, the runaway.
    EXPECT_TRUE(DcPartyState::IsPartyReady(player, 90.0f, 75.0f, 30.0f, &camp));
    // With the backstop the 77yd+ real gap trips the gate...
    EXPECT_FALSE(DcPartyState::IsPartyReady(player, 90.0f, 75.0f, 30.0f, &camp, 60.0f));
    // ...and every member reports as the limiting reason (LIFO order, capped).
    EXPECT_EQ(DcPartyState::DescribePartyNotReady(player, 90.0f, 75.0f, 30.0f, &camp, 60.0f),
              "Waiting on Member4 (out of range), Member3 (out of range), "
              "Member2 (out of range) +1 more");

    // Tank back inside the cap: ready again (members still set at the camp).
    player->Relocate(40.0f, 0.0f, 0.0f);
    EXPECT_TRUE(DcPartyState::IsPartyReady(player, 90.0f, 75.0f, 30.0f, &camp, 60.0f));
}

// 10. A member who left the run and came back in ANOTHER COPY of the same
// dungeon (same map id, different Map object: their own client logged in and
// loaded the character from its saved position, mod-overseer#523). The tank
// used to wait on them forever, "waiting on Member3 (out of range)", because a
// map-id compare called them present. They are not here and can never arrive,
// so the readiness gate must not count them.
TEST_F(DungeonClearGroupTest, GroupMemberInAnotherCopyIsNotWaitedOn)
{
    TestMap otherCopy;
    members[2]->MoveToTestMap(&otherCopy);
    members[2]->SetMapId(1);                     // same dungeon id as the tank
    members[2]->Relocate(500.0f, 0.0f, 0.0f);    // far away, in their own copy
    EnterWorld();

    EXPECT_TRUE(DcPartyState::IsPartyReady(player, 90.0f, 75.0f, 30.0f));
    EXPECT_EQ(DcPartyState::DescribePartyNotReady(player, 90.0f, 75.0f, 30.0f), "");

    // Leave the other copy before it is destroyed.
    LeaveWorld();
    members[2]->MoveToTestMap(testMap);
}

// 11. A member who is not in the world (mid-teleport or being logged out) is
// not "here" either, and the walk must not touch its Map at all.
TEST_F(DungeonClearGroupTest, GroupMemberOutOfWorldIsNotWaitedOn)
{
    members[1]->Relocate(500.0f, 0.0f, 0.0f);
    EnterWorld();
    members[1]->SetTestInWorld(false);

    EXPECT_TRUE(DcPartyState::IsPartyReady(player, 90.0f, 75.0f, 30.0f));
    EXPECT_EQ(DcPartyState::DescribePartyNotReady(player, 90.0f, 75.0f, 30.0f), "");
}

// 12. The roster side of the same event: the give-up rung (DcPartyWaitDecision)
// needs to know who is still in the run versus merely in the group.
TEST_F(DungeonClearGroupTest, PartyPresenceNamesTheMemberInAnotherCopy)
{
    TestMap otherCopy;
    members[2]->MoveToTestMap(&otherCopy);
    members[2]->SetMapId(1);
    EnterWorld();

    DcPartyState::PartyPresence const presence = DcPartyState::GetPartyPresence(player);
    EXPECT_EQ(presence.presentAlive, 4u);
    EXPECT_EQ(presence.rosterAlive, 5u);
    EXPECT_EQ(presence.absentNames, "Member3");

    LeaveWorld();
    members[2]->MoveToTestMap(testMap);
}

TEST_F(DungeonClearGroupTest, PartyPresenceCountsDeadMembersOnSameMap)
{
    // Kill two members but keep them on the same map.
    members[2]->SetHealth(0);
    members[2]->setDeathState(DeathState::Dead);
    members[3]->SetHealth(0);
    members[3]->setDeathState(DeathState::Dead);
    ASSERT_FALSE(members[2]->IsAlive());
    ASSERT_FALSE(members[3]->IsAlive());
    EnterWorld();

    DcPartyState::PartyPresence const presence = DcPartyState::GetPartyPresence(player);
    EXPECT_EQ(presence.presentAlive, 3u);  // tank + 2 living members
    EXPECT_EQ(presence.rosterAlive, 3u);   // dead don't count in rosterAlive
    EXPECT_EQ(presence.rosterDead, 2u);
    EXPECT_EQ(presence.rosterHasHealer, false);

    LeaveWorld();
}

TEST_F(DungeonClearGroupTest, DeadMembersInAnotherCopyRemainKnownRosterDeaths)
{
    TestMap otherCopy;
    members[2]->MoveToTestMap(&otherCopy);
    members[2]->SetMapId(1);
    members[2]->setDeathState(DeathState::Dead);
    EnterWorld();
    DcPartyState::PartyPresence const presence = DcPartyState::GetPartyPresence(player);
    EXPECT_EQ(presence.presentAlive, 4u);
    EXPECT_EQ(presence.rosterAlive, 4u);
    EXPECT_EQ(presence.rosterDead, 1u);
    EXPECT_EQ(presence.soleLivingMember, nullptr);
    LeaveWorld();
    members[2]->MoveToTestMap(testMap);
}

TEST_F(DungeonClearGroupTest, OutOfWorldMembersAreNotInventedAsKnownDeaths)
{
    members[2]->setDeathState(DeathState::Dead);
    EnterWorld();
    members[2]->SetTestInWorld(false);
    DcPartyState::PartyPresence const presence = DcPartyState::GetPartyPresence(player);
    EXPECT_EQ(presence.presentAlive, 4u);
    EXPECT_EQ(presence.rosterAlive, 4u);
    EXPECT_EQ(presence.rosterDead, 0u);
    LeaveWorld();
}

// The registered owner may be a released ghost while the last survivor is
// still inside. Count the whole known roster, not the owner's current map.
TEST_F(DungeonClearGroupTest, DeadOwnerOutsideStillObservesTheSoleSurvivor)
{
    TestMap graveyard;
    player->MoveToTestMap(&graveyard);
    player->setDeathState(DeathState::Dead);
    ASSERT_FALSE(player->IsAlive());
    for (unsigned i = 1; i < 4; ++i)
    {
        members[i]->MoveToTestMap(&graveyard);
        members[i]->setDeathState(DeathState::Dead);
        ASSERT_FALSE(members[i]->IsAlive());
    }
    EnterWorld();
    auto const presence = DcPartyState::GetPartyPresence(player);
    EXPECT_EQ(presence.presentAlive, 0u);
    ASSERT_EQ(presence.rosterAlive, 1u);
    ASSERT_EQ(presence.rosterDead, 4u);
    ASSERT_EQ(presence.soleLivingMember, members[0]);
    DcNoKillDecision::Inputs in;
    in.rosterAlive = presence.rosterAlive;
    in.rosterDead = presence.rosterDead;
    in.dungeonParty = true;
    // The fixture links members with SetGroup, so Group::GetMembersCount() is 0 here;
    // the canonical slot count of this five-player party is stated directly.
    in.rosterComplete = presence.rosterAlive + presence.rosterDead == 5u;
    std::uint32_t stamp = 0;
    DcNoKillDecision::PartialWipeState partial;
    in.nowMs = 5000;
    EXPECT_FALSE(DcNoKillDecision::Tick(stamp, partial, in).end);
    DcNoKillDecision::Result result;
    for (in.nowMs = 10000; in.nowMs <= 95000; in.nowMs += 5000)
        result = DcNoKillDecision::Tick(stamp, partial, in);
    EXPECT_TRUE(result.end);
    LeaveWorld();
    player->MoveToTestMap(testMap);
    for (TestPlayer* member : members)
        member->MoveToTestMap(testMap);
}

TEST_F(DungeonClearGroupTest, PendingResurrectionOfferPreservesTheSoleSurvivorsRecovery)
{
    player->setDeathState(DeathState::Dead);
    for (unsigned i = 1; i < 4; ++i)
        members[i]->setDeathState(DeathState::Dead);
    EnterWorld();
    members[1]->setResurrectRequestData(members[0]->GetGUID(), members[0]->GetMapId(),
                                      0.0f, 0.0f, 0.0f, 1, 0);
    auto const presence = DcPartyState::GetPartyPresence(player);
    ASSERT_EQ(presence.soleLivingMember, members[0]);
    ASSERT_TRUE(DcRezRecovery::HoldsResurrectOffer(members[0]));
    DcNoKillDecision::Inputs in;
    in.rosterAlive = presence.rosterAlive;
    in.rosterDead = presence.rosterDead;
    in.dungeonParty = true;
    // The fixture links members with SetGroup, so Group::GetMembersCount() is 0 here;
    // the canonical slot count of this five-player party is stated directly.
    in.rosterComplete = presence.rosterAlive + presence.rosterDead == 5u;
    in.survivorCanResurrect = DcRezRecovery::HoldsResurrectOffer(presence.soleLivingMember);
    std::uint32_t stamp = 0;
    DcNoKillDecision::PartialWipeState partial;
    EXPECT_FALSE(DcNoKillDecision::Tick(stamp, partial, in).end);
    members[1]->clearResurrectRequestData();
    in.survivorCanResurrect = DcRezRecovery::HoldsResurrectOffer(presence.soleLivingMember);
    EXPECT_FALSE(in.survivorCanResurrect);
    in.nowMs = 5000;
    EXPECT_FALSE(DcNoKillDecision::Tick(stamp, partial, in).end);
    DcNoKillDecision::Result result;
    for (in.nowMs = 10000; in.nowMs <= 95000; in.nowMs += 5000)
        result = DcNoKillDecision::Tick(stamp, partial, in);
    EXPECT_TRUE(result.end);
    LeaveWorld();
}

TEST_F(DungeonClearGroupTest, DeadOwnerOutsideDoesNotMistakeFourLivingMembersForAWipe)
{
    TestMap graveyard;
    player->MoveToTestMap(&graveyard);
    player->setDeathState(DeathState::Dead);
    ASSERT_FALSE(player->IsAlive());
    EnterWorld();
    auto const presence = DcPartyState::GetPartyPresence(player);
    EXPECT_EQ(presence.presentAlive, 0u);
    EXPECT_EQ(presence.rosterAlive, 4u);
    EXPECT_EQ(presence.rosterDead, 1u);
    EXPECT_EQ(presence.soleLivingMember, nullptr);
    LeaveWorld();
    player->MoveToTestMap(testMap);
}

TEST_F(DungeonClearGroupTest, LivingMembersElsewhereAreNotInventedAsDeaths)
{
    TestMap otherCopy;
    for (TestPlayer* member : members)
    {
        member->MoveToTestMap(&otherCopy);
        member->SetMapId(1);
    }
    EnterWorld();
    DcPartyState::PartyPresence const presence = DcPartyState::GetPartyPresence(player);
    EXPECT_EQ(presence.presentAlive, 1u);
    EXPECT_EQ(presence.rosterAlive, 5u);
    EXPECT_EQ(presence.rosterDead, 0u);
    EXPECT_EQ(presence.soleLivingMember, nullptr);
    LeaveWorld();
    for (TestPlayer* member : members)
        member->MoveToTestMap(testMap);
}

class DungeonClearStatusTest : public DungeonClearTestBase
{
protected:
    void SetUp() override
    {
        DungeonClearTestBase::SetUp();
        session = new WorldSession(1, "tank", 0, nullptr, SEC_PLAYER, EXPANSION_WRATH_OF_THE_LICH_KING,
            0, LOCALE_enUS, 0, false, false, 0);
        session->InitRBACDataForTest();
        player = new TestPlayer(session);
        player->ForceInitValues(1);
        player->SetTestMap(testMap);
        player->SetName("Tank");
        session->SetPlayer(player);
        player->SetSession(session);
        player->SetMapId(1);
        player->Relocate(0.0f, 0.0f, 0.0f);

        context = new MockAiObjectContext();
        botAI = new MockPlayerbotAI(player, context);
        context->SetAI(botAI);

        // Register default values for context. The run-level state (enabled /
        // paused / pause reason + door / selected boss / leader-fight latches) is
        // one owned struct now — DcRunState, read via DcRun::Of.
        context->SetRefValue<DcRunState>("dungeon clear run state", DcRunState{});
        context->SetValue<std::optional<DungeonBossInfo>>("next dungeon boss", std::nullopt);
        context->SetRefValue<std::unordered_set<uint32>>("dungeon clear skipped", {});
        context->SetRefValue<std::string>("dungeon clear stall reason", "");
        context->SetValue<Unit*>("current target", nullptr);
        context->SetValue<ObjectGuid>("dungeon clear blocking door", ObjectGuid::Empty);
        context->SetValue<bool>("has available loot", false);
        context->SetValue<bool>("can loot", false);
        // A reference value, as production registers it (DungeonClearStateValues.h):
        // DisableDungeonClear reads it as std::string&, and a by-value entry
        // fails that dynamic_cast and returns null.
        context->SetRefValue<std::string>("dungeon clear phase", "idle");
        // Approach FSM state read by BuildStatusPayload (the long-path cache's
        // target entry drives the routeReady display); one owned struct now.
        context->SetRefValue<DcApproachState>("dungeon clear approach state", DcApproachState{});
        // Advanced-pull state read by BuildStatusPayload (the trailing tri-state
        // preference + the live Dynamic verdict).
        context->SetValue<bool>("dungeon clear pull mode", false);
        context->SetValue<uint32>("dungeon clear pull setting", 0);
        // Advanced-pull transient state is one owned struct now (phase + Dynamic
        // verdict live inside it); a default DcPullContext is Idle / no verdict.
        context->SetRefValue<DcPullContext>("dungeon clear pull context", DcPullContext{});
        context->SetValue<ObjectGuid>(DcKey::EngageTrashTarget, ObjectGuid::Empty);
        context->SetRefValue<std::string>(DcKey::LastSaidReason, "");
        context->SetValue<uint32>(DcKey::CurrentHop, 0u);
        context->SetRefValue<std::map<ObjectGuid, uint32>>(DcKey::LootSkip, {});
        context->SetRefValue<ChunkedPathfinder::Result>(DcKey::LongPath,
            ChunkedPathfinder::Result{});
        context->SetRefValue<DungeonFollowerState>(DcKey::FollowerState,
            DungeonFollowerState{});
        context->SetRefValue<std::string>(DcKey::LastStopReason, "");
    }

    void TearDown() override
    {
        // Deleting botAI deletes context automatically
        delete botAI;

        // Intentional leaks
        session = nullptr;
        player = nullptr;
        DungeonClearTestBase::TearDown();
    }

    WorldSession* session = nullptr;
    TestPlayer* player = nullptr;
    MockAiObjectContext* context = nullptr;
    MockPlayerbotAI* botAI = nullptr;
};

// Test status push when mod-dungeon-clear is disabled
TEST_F(DungeonClearStatusTest, StatusDisabled)
{
    std::string expected = "STATUS\t0\t0\tNone\t\t0\toff\t\t0\t0";
    EXPECT_EQ(DcStatusPublisher::BuildStatusPayload(botAI), expected);
}

TEST_F(DungeonClearStatusTest, DisableDungeonClearKeepsLastStopReason)
{
    std::string const reason = "the party never became ready after 180s";
    DcActionShared::DisableDungeonClear(botAI, reason);

    std::string const& got =
        context->GetValue<std::string&>(DcKey::LastStopReason)->Get();
    EXPECT_EQ(got, reason);
}

TEST_F(DungeonClearStatusTest, DisableDungeonClearOverwritesLastStopReason)
{
    DcActionShared::DisableDungeonClear(botAI, "the party never became ready after 180s");
    EXPECT_EQ(context->GetValue<std::string&>(DcKey::LastStopReason)->Get(),
              "the party never became ready after 180s");
    DcActionShared::DisableDungeonClear(botAI, "a different stop reason");
    EXPECT_EQ(context->GetValue<std::string&>(DcKey::LastStopReason)->Get(),
              "a different stop reason");
}

// A new run starts with no stop reason: the one an earlier run left must not
// be read back as the reason the new run ends (wow-overseer#1518).
TEST_F(DungeonClearStatusTest, ClearRunReasonsClearsLastStopReason)
{
    DcActionShared::DisableDungeonClear(botAI, "the party never became ready after 180s");
    ASSERT_EQ(context->GetValue<std::string&>(DcKey::LastStopReason)->Get(),
              "the party never became ready after 180s");
    context->GetValue<std::string&>(DcKey::StallReason)->Get() = "door_blocked";
    context->GetValue<std::string&>(DcKey::LastSaidReason)->Get() = "door_blocked";
    context->GetValue<std::string&>(DcKey::Phase)->Get() = "advancing";

    DcActionShared::ClearRunReasons(context);

    EXPECT_TRUE(context->GetValue<std::string&>(DcKey::LastStopReason)->Get().empty());
    EXPECT_TRUE(context->GetValue<std::string&>(DcKey::StallReason)->Get().empty());
    EXPECT_TRUE(context->GetValue<std::string&>(DcKey::LastSaidReason)->Get().empty());
    EXPECT_TRUE(context->GetValue<std::string&>(DcKey::Phase)->Get().empty());
}

// The `dc on` path is what starts a run; it must route through the helper that
// clears the stop reason, not clear the per-run strings by hand and miss it.
TEST(DungeonClearRunStart, DcOnClearsLastStopReason)
{
    std::string const code = DcSourceScan::StripComments(DcSourceScan::ReadFile(
        DcSourceScan::ModuleSrc() / "Ai" / "Dungeon" / "DungeonClear" / "Action" /
        "DungeonClearChatActions.cpp"));
    std::size_t const begin = code.find("bool DcOnAction::Execute(");
    ASSERT_NE(begin, std::string::npos);
    std::size_t const end = code.find("\nbool ", begin + 1);
    std::string const body = code.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
    EXPECT_EQ(DcSourceScan::CallOffsets(body, "ClearRunReasons").size(), 1u)
        << "DcOnAction::Execute must call DcActionShared::ClearRunReasons once";
}

// Test status push when paused with no recorded reason: detail falls back to a
// generic hold so the panel never shows an empty paused state.
TEST_F(DungeonClearStatusTest, StatusPaused)
{
    DcRun::Of(context).enabled = true;
    DcRun::Of(context).paused = true;

    std::string expected = "STATUS\t1\t0\tNone\t\t0\tpaused\tholding position\t0\t0";
    EXPECT_EQ(DcStatusPublisher::BuildStatusPayload(botAI), expected);
}

// Test status push when paused with a recorded reason (manual hold or a door
// the tank can't open): the reason rides in the detail field for the panel.
TEST_F(DungeonClearStatusTest, StatusPausedWithReason)
{
    DcRun::Of(context).enabled = true;
    DcRun::Of(context).paused = true;
    DcRun::Of(context).pauseReason = "a closed door is blocking the path";

    std::string expected =
        "STATUS\t1\t0\tNone\t\t0\tpaused\ta closed door is blocking the path\t0\t0";
    EXPECT_EQ(DcStatusPublisher::BuildStatusPayload(botAI), expected);
}

// A stall with a flagged blocking door is only reported as "door_blocked"
// when the door GO resolves AND still reads closed RIGHT NOW — the cached
// blocking-door value and the stall string both outlive the door opening, and
// trusting them kept the panel shouting "Blocked" at an open gate. Here the
// GUID resolves to nothing (no GO exists in the test map), so the truthful
// report is the generic stall, not a door claim we can't verify.
TEST_F(DungeonClearStatusTest, StatusStalledDoorUnverifiedFallsBackToStalled)
{
    DcRun::Of(context).enabled = true;
    context->SetRefValue<std::string>("dungeon clear stall reason", "door_blocked");
    context->SetValue<ObjectGuid>("dungeon clear blocking door", ObjectGuid(uint64(12345)));

    std::string expected = "STATUS\t1\t0\tNone\tdoor_blocked\t0\tstalled\t\t0\t0";
    EXPECT_EQ(DcStatusPublisher::BuildStatusPayload(botAI), expected);
}

// Test status push when looting
TEST_F(DungeonClearStatusTest, StatusLooting)
{
    DcRun::Of(context).enabled = true;
    context->SetValue<bool>("has available loot", true);

    std::string expected = "STATUS\t1\t0\tNone\t\t0\tlooting\tCollecting loot.\t0\t0";
    EXPECT_EQ(DcStatusPublisher::BuildStatusPayload(botAI), expected);
}

// Test status push when fighting trash
TEST_F(DungeonClearStatusTest, StatusFightingTrash)
{
    DcRun::Of(context).enabled = true;
    player->SetUnitFlag(UNIT_FLAG_IN_COMBAT); // make bot IsInCombat() return true

    // Set up a mock target player named "Goblin"
    WorldSession* targetSession = new WorldSession(9, "goblin", 0, nullptr, SEC_PLAYER, EXPANSION_WRATH_OF_THE_LICH_KING,
        0, LOCALE_enUS, 0, false, false, 0);
    targetSession->InitRBACDataForTest();
    TestPlayer* target = new TestPlayer(targetSession);
    target->ForceInitValues(9);
    target->SetTestMap(testMap);
    target->SetName("Goblin");

    context->SetValue<Unit*>("current target", target);

    std::string expected = "STATUS\t1\t0\tNone\t\t0\tfighting_trash\tFighting Goblin.\t0\t0";
    EXPECT_EQ(DcStatusPublisher::BuildStatusPayload(botAI), expected);
}



// --- DcDoorIndex::NeedsRebuild (door-list cache policy) -------------------

TEST(DcDoorIndexTest, RebuildsWhenNeverBuilt)
{
    // builtMs == 0 is the "never built" sentinel -> always rebuild.
    EXPECT_TRUE(DcDoorIndex::NeedsRebuild(0, 1000, 100, 100));
}

TEST(DcDoorIndexTest, NoRebuildWhenFreshAndSameSize)
{
    // Built 500ms ago, store size unchanged, under the 2000ms TTL -> reuse.
    EXPECT_FALSE(DcDoorIndex::NeedsRebuild(1000, 1500, 200, 200));
}

TEST(DcDoorIndexTest, RebuildsOnStoreSizeDelta)
{
    // Grids streamed in/out: store grew/shrank -> rebuild even if fresh.
    EXPECT_TRUE(DcDoorIndex::NeedsRebuild(1000, 1100, 200, 201));
    EXPECT_TRUE(DcDoorIndex::NeedsRebuild(1000, 1100, 201, 200));
}

TEST(DcDoorIndexTest, RebuildsOnTtlExpiry)
{
    // Same size but the snapshot has aged past kRebuildMs (2000ms).
    EXPECT_FALSE(DcDoorIndex::NeedsRebuild(1000, 1000 + DcDoorIndex::kRebuildMs - 1, 50, 50));
    EXPECT_TRUE(DcDoorIndex::NeedsRebuild(1000, 1000 + DcDoorIndex::kRebuildMs, 50, 50));
}

// --- DcTickMemo::MemoValid (within-tick window) --------------------------

TEST(DcTickMemoTest, ZeroStampIsNeverValid)
{
    // stampMs == 0 is the "never filled" sentinel.
    EXPECT_FALSE(DcTickMemo::MemoValid(0, 0));
    EXPECT_FALSE(DcTickMemo::MemoValid(0, 1000));
}

TEST(DcTickMemoTest, WithinWindowIsValidBoundaryInclusive)
{
    EXPECT_TRUE(DcTickMemo::MemoValid(1000, 1000));                                  // same instant
    EXPECT_TRUE(DcTickMemo::MemoValid(1000, 1000 + DcTickMemo::kMemoWindowMs));      // exactly at the edge
}

TEST(DcTickMemoTest, PastWindowIsStale)
{
    // One ms past the 50ms window — and a full AI tick (>=100ms) later.
    EXPECT_FALSE(DcTickMemo::MemoValid(1000, 1000 + DcTickMemo::kMemoWindowMs + 1));
    EXPECT_FALSE(DcTickMemo::MemoValid(1000, 1100));
}

TEST(DcTickMemoTest, MsWraparoundIsHandled)
{
    // stamp just below the uint32 ceiling, now just after wrap: getMSTimeDiff
    // semantics give a small positive delta, so a near-stamp stays valid.
    std::uint32_t const stamp = 0xFFFFFFF0u;     // ceiling - 15
    EXPECT_TRUE(DcTickMemo::MemoValid(stamp, 0x00000005u));    // 20ms across the wrap
    EXPECT_FALSE(DcTickMemo::MemoValid(stamp, 0x00000040u));   // ~80ms across the wrap
}

TEST(DcTickMemoTest, EnsureFreshResetsFieldsOnNewTick)
{
    DcTickMemo m;
    m.EnsureFresh(1000);            // opens a tick
    m.atBossEngage = 1;
    m.betweenPullsReadyStrict = 0;
    m.EnsureFresh(1000 + 10);       // same tick (<=50ms) -> fields survive
    EXPECT_EQ(m.atBossEngage, 1);
    EXPECT_EQ(m.betweenPullsReadyStrict, 0);
    m.EnsureFresh(1000 + 200);      // a new tick -> all fields cleared to -1
    EXPECT_EQ(m.atBossEngage, -1);
    EXPECT_EQ(m.betweenPullsReadyStrict, -1);
    EXPECT_EQ(m.betweenPullsReadyLoose, -1);
}

// The Chest of the Seven holds the Tomb of the Seven's whole reward, and with
// IgnoreChests on (the default) it was skipped like a trash chest. Encounter
// chests bypass that; ordinary trash chests and the hook-owned chests do not.
TEST(DcEncounterChestsTest, BossRewardChestsAreListed)
{
    EXPECT_TRUE(DcEncounterChests::IsEncounterChest(169243));  // Chest of The Seven
    EXPECT_TRUE(DcEncounterChests::IsEncounterChest(190663));  // Dark Runed Chest (CoS)
    EXPECT_TRUE(DcEncounterChests::IsEncounterChest(193603));  // Cache of Eregos (H)
}

TEST(DcEncounterChestsTest, TrashAndHookOwnedChestsAreNot)
{
    EXPECT_FALSE(DcEncounterChests::IsEncounterChest(75298));   // Large Solid Chest
    EXPECT_FALSE(DcEncounterChests::IsEncounterChest(160845));  // Dark Coffer (key lock)
    EXPECT_FALSE(DcEncounterChests::IsEncounterChest(184465));  // Cache of the Legion (Mechanar hook)
    EXPECT_FALSE(DcEncounterChests::IsEncounterChest(185119));  // Dust Covered Chest (chess conductor)
    EXPECT_FALSE(DcEncounterChests::IsEncounterChest(0));
}

// `.dc go` takes a boss entry or a name from any player in the group. An entry
// is all digits and fits 32 bits; anything else is a name. Nothing here throws:
// the chat path catches no exception, so a throw ends the worldserver
// (mod-dungeon-clear#193).
TEST(DcCommandParam, ReadsAnEntryThatFits)
{
    EXPECT_EQ(DcCommandParam::ParseEntry("9019"), std::optional<uint32>(9019u));  // Emperor Dagran Thaurissan
    EXPECT_EQ(DcCommandParam::ParseEntry("0"), std::optional<uint32>(0u));
    EXPECT_EQ(DcCommandParam::ParseEntry("4294967295"), std::optional<uint32>(4294967295u));
}

TEST(DcCommandParam, ANumberPastThirtyTwoBitsIsNotAnEntry)
{
    // One past 32 bits: std::stoul read it on Linux and the cast to uint32 made it 0.
    EXPECT_FALSE(DcCommandParam::ParseEntry("4294967296").has_value());
    // Past unsigned long on every platform: std::stoul threw std::out_of_range.
    EXPECT_NO_THROW(DcCommandParam::ParseEntry("99999999999999999999"));
    EXPECT_FALSE(DcCommandParam::ParseEntry("99999999999999999999").has_value());
    EXPECT_FALSE(DcCommandParam::ParseEntry(std::string(400, '9')).has_value());
}

TEST(DcCommandParam, AnythingButDigitsIsAName)
{
    EXPECT_FALSE(DcCommandParam::ParseEntry("").has_value());
    EXPECT_FALSE(DcCommandParam::ParseEntry("-1").has_value());
    EXPECT_FALSE(DcCommandParam::ParseEntry("+5").has_value());
    EXPECT_FALSE(DcCommandParam::ParseEntry(" 12").has_value());
    EXPECT_FALSE(DcCommandParam::ParseEntry("12a").has_value());
    EXPECT_FALSE(DcCommandParam::ParseEntry("Magmus").has_value());
    EXPECT_FALSE(DcCommandParam::ParseEntry(std::string("1\xb2")).has_value());  // a byte past ASCII
}

// The chat actions read player-typed parameters on the world thread. A throwing
// std::sto* there is a worldserver crash, so the file reads numbers through
// DcCommandParam instead.
TEST(DcCommandParam, ChatActionsCallNoThrowingNumberParse)
{
    std::string const code = DcSourceScan::StripComments(DcSourceScan::ReadFile(
        DcSourceScan::ModuleSrc() / "Ai" / "Dungeon" / "DungeonClear" / "Action" /
        "DungeonClearChatActions.cpp"));
    ASSERT_FALSE(code.empty());
    for (char const* parse : {"stoi", "stol", "stoll", "stoul", "stoull", "stof", "stod", "stold"})
    {
        std::vector<std::size_t> const hits = DcSourceScan::CallOffsets(code, parse);
        for (std::size_t const at : hits)
            ADD_FAILURE() << "DungeonClearChatActions.cpp:" << DcSourceScan::LineOf(code, at)
                          << " calls std::" << parse << ", which throws on a player's bad input";
    }
}
