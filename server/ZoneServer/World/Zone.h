#pragma once
#pragma once
#include "ServerCore/JobSystem/JobSerializer.h"
#include "ServerCore/Protocol/ProtocolTypes.h"

#include "Combat/CombatStat.h"

#include "World/AoiGrid.h"
#include "World/DropSystem.h"
#include "World/PartyMirror.h"

class Player;
using PlayerRef = std::shared_ptr<Player>;

class Monster;
using MonsterRef = std::shared_ptr<Monster>;

struct RewardResult;
struct SkillEffectData;
struct SkillData;
struct HitArea;
struct REQ_SkillCastPacket;

// DropOwner, DropItem → World/DropSystem.h

// 보상 그룹 (파티 / 솔로)
struct RewardGroup
{
    uint64_t partyID = 0;
    uint64_t playerID = 0;
    int64_t damage = 0;
    std::vector<PlayerRef> recipients; // 근처 그룹원
};

// 스킬 판정 결과 (대상 / 방향 / 이펙트 중심)
struct SkillResolve
{
    std::vector<Monster*> targets;  // Enemy 스킬 대상
    std::vector<PlayerRef> players; // self / Ally 스킬 대상
    Monster* mainTarget = nullptr;  // 지정 대상 Enemy
    PlayerRef mainPlayer;           // 지정 대상 Ally
    float dirX = 0.f, dirZ = 0.f;
    float aimX = 0.f, aimY = 0.f, aimZ = 0.f;
};

class Zone : public JobSerializer<Zone>
{
  public:
    explicit Zone(uint32_t zoneID, uint32_t channelID);
    ~Zone() = default;

    uint32_t GetZoneID() const
    {
        return zoneID_;
    }
    uint32_t GetChannelID() const
    {
        return channelID_;
    }

    // 서버 시작 시 1회 Zone에 몬스터 정보 세팅
    void InitMonster();

    // 존 입장
    void Enter(PlayerRef player);
    // 존 퇴장
    void Leave(uint64_t playerId);

    // 종료
    void HandleDisconnect(uint64_t sessionID);

    void HandleClientPacket(uint64_t sessionID, uint8_t* payload, uint16_t size);
    // 캐릭터 무브
    void HandleMove(uint64_t playerId, float x, float y, float z);

    // 존 이동
    void HandlePortal(uint64_t playerId, uint32_t portalID);

    // 포탈 이동
    void HandlePortalRequest(const PlayerRef& player, uint32_t portalID);

    // 플레이어에 전달
    void SendTo(const PlayerRef& player, const void* data, uint16_t size);
    // 모든 플레이어에 전달
    void BroadCast(const void* data, uint16_t size, uint64_t exceptPlayerID = 0);

    // 모든 플레이어 저장 요청 후 Zone 비우기. 끝나면 onDone 호출 (Zone 스레드에서)
    void SaveAllAndClear(std::function<void()> onDone = nullptr);
    void HandleGatewayLost()
    {
        SaveAllAndClear();
    } // 기존 함수는 이걸 부르도록

    // 틱 타이머
    void RequestTick();
    void Shutdown(std::function<void()> onDone);

    void HandlePartySync(uint64_t playerID, uint64_t partyID);

  private:
    void HandleReadyToSpawn(uint64_t sessionID, uint8_t* payload, uint16_t size);

    // 실시간 업데이트
    void Update();

    // 몬스터 행동 업데이트
    void UpdateMonster(Monster& monster, float dt, std::chrono::steady_clock::time_point now);
    // 가까운 플레이어 탐색
    PlayerRef FindNearestPlayer(const Monster& monster, float range) const;
    // 클라이언트에 전송
    void BroadcastMonsterMove(const Monster& monster);

    // ======== 전투 (ZoneCombat.cpp) ========
    // 기본 공격
    void HandleAttack(const PlayerRef& attacker, ObjectType targetType, uint64_t targetUID, float dirX, float dirZ);
    void MonsterAttack(Monster& monster, const PlayerRef& target);
    void BroadcastMonsterHp(const Monster& monster);
    void OnMonsterDead(Monster& monster);

    // 판정 범위 안 몬스터를 기준점에서 가까운 순으로 최대 maxCount마리
    void CollectMonstersInArea(const HitArea& area, size_t maxCount, std::vector<Monster*>& out) const;

    // 스킬
    void HandleSkillCast(const PlayerRef& caster, const REQ_SkillCastPacket& req);

    // 범위 별 대상 수집, 방향/이펙트 중심 결정.
    bool ResolveSkillTargets(
        const PlayerRef& caster,
        const SkillData& skill,
        const std::vector<SkillEffectData>& effects,
        const REQ_SkillCastPacket& req,
        SkillResolve& out,
        SkillFailReason& reason) const;

    // 자원/쿨타임 소모 -> 효과 적용 -> 결과 전송 -> 타겟 사망 처리
    void ExecuteSkill(
        const PlayerRef& caster,
        const SkillData& skill,
        const std::vector<SkillEffectData>& effects,
        const SkillResolve& res,
        std::chrono::steady_clock::time_point now);

    // 스킬 실패
    void SendSkillFail(const PlayerRef& caster, uint32_t skillID, SkillFailReason reason);

    // 시전(캐스팅)
    // 종료 캐스팅 처리
    void UpdateCasting(std::chrono::steady_clock::time_point now);
    void CompleteCasting(const PlayerRef& caster, std::chrono::steady_clock::time_point now);
    // 캐스팅 취소
    void CancelCasting(const PlayerRef& player, CastCancelReason reason);
    void BroadcastCastCancel(const Player& player, uint32_t skillID, CastCancelReason reason);

    // 몬스터 1마리 효과 적용 (데미지, 디버프, 도트)
    int32_t ApplySkillEffect(
        const PlayerRef& caster,
        const std::vector<SkillEffectData>& effects,
        Monster& monster,
        std::chrono::steady_clock::time_point now);

    // 몬스터 지속 효과 (디버프 도트) 처리
    bool UpdateMonsterEffects(Monster& monster, std::chrono::steady_clock::time_point now);

    // 사망 / 부활
    void HandleRevive(const PlayerRef& player);
    void RevivePlayer(const PlayerRef& player);
    // ======== 전투 End ========

    // ==== 지속 효과 ====

    void ApplyPlayerEffects(
        const PlayerRef& target,
        uint64_t casterID,
        const CombatStat& casterStat,
        const std::vector<SkillEffectData>& effects,
        const std::chrono::steady_clock::time_point now);

    void UpdatePlayerEffects(std::chrono::steady_clock::time_point now);

    void OnPlayerDead(const PlayerRef& player);

    void SendEffectUpdate(const PlayerRef& player, const StatModifier& mod, int32_t remainMs);

    void OnPlayerStatChanged(const PlayerRef& player);
    void BroadcastPlayerStat(const PlayerRef& player);
    // ========================

    void RespawnMonster(Monster& monster);

    // 보상 지급
    void GiveRewards(const PlayerRef& player, const std::vector<RewardResult>& rewards);
    void DistributeRewards(const Monster& monster);

    void BuildRewardGroups(const Monster& monster, std::vector<RewardGroup>& out) const;
    // 경험치/골드: 데미지 준 전원에게 기여도 비율로
    void DistributeExpGold(const std::vector<RewardGroup>& groups, uint64_t totalExp, uint64_t totalGold);
    // 드랍 아이템: 1등 그룹(파티/솔로)만
     void DistributeDrops(
        const Monster& monster, const std::vector<RewardGroup>& groups, const std::vector<RewardResult>& drops);

    // 보상 받을 수 있는 상태인지 체크
    bool CanReceiveReward(const Player& player, const Monster& monster) const;
    // 그룹(파티 or 솔로) 인원 체크
    void CollectRewardRecipients(
        uint64_t partyID, uint64_t playerID, const Monster& monster, std::vector<PlayerRef>& out) const;

    void SpawnLootDrop(
        const Monster& monster,
        const RewardResult& r,
        uint64_t partyID,
        const std::vector<PlayerRef>& recipients,
        std::chrono::steady_clock::time_point now);

    uint64_t NextRoundRobin(uint64_t partyID, const std::vector<PlayerRef>& recipients);
    void RollLootDice(
        const Monster& monster,
        const RewardResult& r,
        const std::vector<PlayerRef>& recipients,
        std::chrono::steady_clock::time_point now);

    PartyLootRule GetLootRule(uint64_t partyID) const;
    void ReleasePartyLootIfEmpty(uint64_t partyID);

    uint64_t SpawnDrop(
        uint32_t itemID,
        uint32_t count,
        float x,
        float y,
        float z,
        const DropOwner& onwer,
        std::chrono::steady_clock::time_point now);

    void RegenPlayers();

    void SendPlayerStat(const PlayerRef& to, const PlayerRef& player);
    void AutoSaveTick(); // 자동 저장 처리

    // 부하 테스트용
    void RecordTickStat(std::chrono::steady_clock::time_point tickStart, double gapMs, float dt);

    // AOI (시야)
    AoiCell CellOf(const Player& player) const;
    // 범위 내 플레이어 수집
    void CollectPlayers(const std::vector<AoiCell>& cells, uint64_t exceptPlayerID, std::vector<PlayerRef>& out) const;
    // targets에 있는 플레이어에게 data 전송
    void MulticastTo(const std::vector<PlayerRef>& targets, const void* data, uint16_t size);
    // 범위 내 모든 유저
    void BroadcastNear(AoiCell center, const void* data, uint16_t size, uint64_t exceptPlayerID = 0);
    // 범위 내 플레이어에게만 전송
    void SendSpawns(const PlayerRef& to, const std::vector<PlayerRef>& list);           // list → to 에게 등장
    void SpawnPlayerTo(const PlayerRef& player, const std::vector<PlayerRef>& viewers); // player → viewers 에게 등장
    void DespawnPlayerTo(uint64_t playerID, const std::vector<PlayerRef>& viewers);
    void OnPlayerCellChanged(const PlayerRef& player, AoiCell from, AoiCell to);

    // AOI (몬스터)
    AoiCell CellOf(const Monster& monster) const;
    void CollectMonsters(const std::vector<AoiCell>& cells, std::vector<Monster*>& out) const;
    // 판정 범위 안 casterID의 아군(본인 + 같은 파티원)을 기준점에서 가까운 순으로 최대 maxCount명
    // deadOnly: true면 죽은 플레이어만 (부활), false면 살아 있는 플레이어만
    void CollectAlliesInArea(
        const HitArea& area, uint64_t casterID, size_t maxCount, bool deadOnly, std::vector<PlayerRef>& out) const;

    void SendMonsterSpawns(const PlayerRef& to, const std::vector<Monster*>& list);
    void DespawnMonstersTo(const PlayerRef& to, const std::vector<Monster*>& list); // list → to 에게서 퇴장
    void OnMonsterCellChanged(Monster& monster, AoiCell from, AoiCell to);
    // 몬스터 위치는 반드시 이 함수로만 바꾼다 (격자 동기화)
    bool MoveMonsterToward(Monster& monster, float tx, float ty, float tz, float step, float stopDist);

    // 드랍 정보 전달
    void UpdateDrops(std::chrono::steady_clock::time_point now);
    // 드랍된 아이템 삭제
    void RemoveDrop(uint64_t dropUID);
    // 드롭 아이템 획득
    void HandlePickup(const PlayerRef& player, uint64_t dropUID);
    // 드롭 정보 플레이어에 전달
    void SendDropSpawns(
        const PlayerRef& to, const std::vector<AoiCell>& cells, std::chrono::steady_clock::time_point now);
    // 드롭 삭제 정보 플레이어에 전달
    void SendDropDespawns(const PlayerRef& to, const std::vector<AoiCell>& cells);

    // 인벤토리 바뀐 슬롯: 중복 제거 → DB 저장 → 클라 알림 (보상 / 줍기 공용)
    void CommitInventoryChange(
        const PlayerRef& player, std::vector<uint16_t>& changedSlots, const std::vector<uint64_t>& removedUIDs = {});

    // 아이템 사용
    void HandleUseItem(const PlayerRef& player, uint32_t itemID);
    // 아이템 삭제
    void HandleDestoryItem(const PlayerRef& player, uint16_t slot, uint64_t itemUID, uint32_t count);

    // 장비 착용
    void HandleEquip(const PlayerRef& player, uint64_t itemUID);
    // 장비 해제
    void HandleUnequip(const PlayerRef& player, EquipSlotType est);
    // 착용/해제 공통: 스탯 재계산
    void OnEquipChanged(const PlayerRef& player, EquipSlotType est);

    uint64_t GetPartyID(uint64_t playerID) const;
    bool IsSameParty(uint64_t a, uint64_t b) const;

    // 파티원 스탯을 지난번 보낸 값과 비교해서 바귄것만 GatewaySever로 전달
    void FlushPartyStats();

  private:
    uint32_t zoneID_;
    uint32_t channelID_;
    std::unordered_map<uint64_t, PlayerRef> players_;

    float partyStatTimer_ = 0.f;
    PartyMirror party_; // Gateway 파티 정보 사본 + 파티원 스탯 보낸 기록 (World/PartyMirror.h)

    std::unordered_set<uint64_t> castingPlayers_;
    std::unordered_map<uint64_t, PlayerRef> sessionToPlayer_; // sessionID -> Player (신규)
    std::unordered_map<uint64_t, MonsterRef> monsters_;       // 스폰중인 몬스터 정보
    uint64_t nextMonsterUID_ = 0;

    std::chrono::steady_clock::time_point lastTick_ = std::chrono::steady_clock::now();

    std::unordered_set<uint64_t> portalPending_; // 포탈 저장 중인 playerID
    std::unordered_set<uint64_t> spawnPending_;  // 스폰 조회 중인 SessionID
    std::atomic<bool> tickPending_{false};

    float regenTimer_ = 0.f;
    float autoSaveTimer_ = 0.f;
    uint32_t autoSaveSlice_ = 0;

    bool closed_ = false; // 존 종료 중

    // AOI 시야 범위
    AoiGrid playerGrid_;
    AoiGrid monsterGrid_;

    DropSystem drops_; // 바닥 아이템 목록 + 격자 (World/DropSystem.h)

    // 틱 측정 (부하 테스트용)
    float tickStatTimer_ = 0.f;
    uint32_t tickStatCount_ = 0;
    int64_t tickWorkSumUs_ = 0; // Update 처리 시간 합 (마이크로초)
    int64_t tickWorkMaxUs_ = 0;
    double tickGapMaxMs_ = 0.0; // 틱 사이 실제 간격 최대 (100ms보다 많이 크면 존이 밀리는 중)

    // [측정] 클라 패킷이 존 작업 큐에서 실행되기까지 기다린 시간
    uint64_t pktCount_ = 0;
    int64_t pktWaitSumUs_ = 0;
    int64_t pktWaitMaxUs_ = 0;
};

using ZoneRef = std::shared_ptr<Zone>;