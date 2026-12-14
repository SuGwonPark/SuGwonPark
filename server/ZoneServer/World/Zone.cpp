#include "pch.h"
#include "World/Zone.h"
#include "World/ZoneInfo.h"
#include "Object/Player.h"

#include "Network/GatewaySession.h"

#include "World/ZoneConstants.h"
#include "Object/Monster.h"
#include "Combat/Combat.h"
#include "Util/MathUtil.h"

#include "Template/PortalTemplate.h"
#include "Template/MonsterSpawnTemplate.h"
#include "Template/MonsterTemplate.h"
#include "Template/RewardTemplate.h"
#include "Template/ZoneTemplate.h"
#include "Template/SkillTemplate.h"
#include "Template/StatTemplate.h"
#include "Template/LevelTemplate.h"
#include "Template/SkillEffectTemplate.h"
#include "Template/ItemTemplate.h"
#include "ServerCore/Template/CharacterTemplate.h"

#include "ServerCore/Manager/SendBufferManager.h"
#include "ServerCore/Utils/util.h"
#include "ServerCore/DB/GameDB.h"
#include "ServerCore/Protocol/InternalPackets.h"

// 존 생명주기: 생성, 입장/퇴장, 스폰 준비, 틱(Update), 자동 회복, 자동 저장, 종료

Zone::Zone(uint32_t zoneID, uint32_t channelID)
    : zoneID_(zoneID), channelID_(channelID), playerGrid_(ZoneConst::AOI_CELL_SIZE),
      monsterGrid_(ZoneConst::AOI_CELL_SIZE), drops_(ZoneConst::AOI_CELL_SIZE)
{
}

void Zone::InitMonster()
{
    for (const auto& sp : MonsterSpawnTemplate::Instance().GetByZone(zoneID_))
    {
        const MonsterData* data = MonsterTemplate::Instance().GetData(sp.monsterID);
        const uint64_t monsterUID = ++nextMonsterUID_;
        auto monster = std::make_shared<Monster>(monsterUID, data, sp.x, sp.y, sp.z);
        monsters_[monsterUID] = monster;
        monsterGrid_.Add(monsterUID, CellOf(*monster));
    }
}

void Zone::Enter(PlayerRef player)
{
    // 1) 나에게: 입장 결과
    RES_EnterGamePacket enter{};
    enter.header.id = PKT_S_ENTER_GAME;
    enter.header.size = sizeof(enter);
    enter.zoneID = zoneID_;
    enter.channelID = channelID_;
    enter.me = ToInfo(*player);
    enter.exp = player->GetExp();
    SendTo(player, &enter, sizeof(enter));

    // 1-1) 나에게: 골드 + 인벤토리 정보
    std::vector<InventorySlotInfo> slots;
    // slots 정보 불러옴
    player->GetInventory().CollectAll(slots);

    RES_InventoryPacket inven{};
    inven.header.id = PKT_S_INVENTORY;
    inven.header.size = sizeof(inven);
    inven.gold = player->GetGold();
    inven.count = static_cast<uint16_t>(slots.size());

    if (SendBufferRef buf = SendBufferManager::MakeList(inven, slots))
        SendTo(player, buf->Buffer(), static_cast<uint16_t>(buf->AllocSize()));

    // 1-2) 나에게: 장착 장비 + 전체 스탯
    std::vector<InventorySlotInfo> equips;
    for (uint8_t i = 1; i < static_cast<uint8_t>(EquipSlotType::Max); ++i)
    {
        const InventoryItemData& e = player->GetEquip(static_cast<EquipSlotType>(i));
        if (!e.IsEmpty())
            equips.push_back(ToSlotInfo(i, e));
    }
    RES_EquipmentPacket pkt{};
    pkt.header.id = PKT_S_EQUIPMENT;
    pkt.count = static_cast<uint16_t>(equips.size());
    if (SendBufferRef buf = SendBufferManager::MakeList(pkt, equips))
        SendTo(player, buf->Buffer(), static_cast<uint16_t>(buf->AllocSize()));

    RES_MyStatPacket st = MakeMyStatPacket(*player);
    SendTo(player, &st, sizeof(st));

    // 2) 나에게: 주변 플레이어 목록
    const AoiCell cell = CellOf(*player);
    std::vector<AoiCell> cells;
    AoiGrid::NearCells(cell, cells);

    std::vector<PlayerRef> nearby;
    CollectPlayers(cells, 0, nearby); // 아직 등록 전이라 나는 없음

    SendSpawns(player, nearby);

    // 나에게 몬스터 목록 (AOI 2단계에서 주변만으로 바꿈)
    std::vector<Monster*> nearMonsters;
    // 주변 몬스터 목록 리스트
    CollectMonsters(cells, nearMonsters);
    // 주변 몬스터 목록 나에게 전달
    SendMonsterSpawns(player, nearMonsters);
    // 주변 드롭 아이템 목록 나에게 전달
    SendDropSpawns(player, cells, std::chrono::steady_clock::now());

    // 3) 주변 플레이어에게: 나 등장
    SpawnPlayerTo(player, nearby);

    // 4) 마지막에 내 정보 등록
    players_[player->GetPlayerID()] = player;
    sessionToPlayer_[player->GetSessionID()] = player;
    playerGrid_.Add(player->GetPlayerID(), cell);
}

void Zone::Leave(uint64_t playerID)
{
    auto it = players_.find(playerID);
    if (it == players_.end())
        return;

    PlayerRef player = it->second; // erase 전에 복사
    const AoiCell cell = CellOf(*player);

    playerGrid_.Remove(playerID, cell);
    sessionToPlayer_.erase(player->GetSessionID());
    castingPlayers_.erase(playerID);
    players_.erase(it);
    // 파티 정보 / 파티 스탯 보낸 기록
    party_.Remove(playerID);

    // 이미 지웟으므로 남은 사람에게만 보냄
    RES_DespawnPacket pkt{};
    pkt.header.id = PKT_S_DESPAWN;
    pkt.header.size = sizeof(pkt);
    pkt.playerID = playerID;
    BroadcastNear(cell, &pkt, sizeof(pkt));
}

void Zone::HandleDisconnect(uint64_t sessionID)
{
    auto self = shared_from_this();
    // 스케쥴 시작
    Post([self, sessionID]() {
        self->spawnPending_.erase(sessionID);

        // 세션 ID 확인 없으면 종료
        auto it = self->sessionToPlayer_.find(sessionID);
        if (it == self->sessionToPlayer_.end())
            return;

        // 세션 캐릭터 정보
        PlayerRef player = it->second;
        const uint64_t playerID = player->GetPlayerID();

        // 포탈 이동중이 아닐 경우
        if (self->portalPending_.count(playerID) == 0)
        {
            // 캐릭터 정보 저장
            GameDB::Instance().SaveCharacterProgressAsync(
                playerID, player->GetGold(), player->GetExp(), player->GetX(), player->GetY(), player->GetZ(),
                player->GetHp(), player->GetMp(), self->GetZoneID());
        }
        // 퇴장 처리
        self->Leave(player->GetPlayerID());
    });
}

void Zone::SaveAllAndClear(std::function<void()> onDone)
{
    auto self = shared_from_this();
    Post([self, onDone = std::move(onDone)]() {
        for (auto& [playerID, player] : self->players_)
        {
            if (self->portalPending_.count(playerID))
                continue; // 포탈 저장이 최종 상태
            GameDB::Instance().SaveCharacterProgressAsync(
                playerID, player->GetGold(), player->GetExp(), player->GetX(), player->GetY(), player->GetZ(),
                player->GetHp(), player->GetMp(), self->zoneID_);
        }
        self->players_.clear();
        self->sessionToPlayer_.clear();
        self->spawnPending_.clear();
        self->playerGrid_.Clear();

        if (onDone)
            onDone(); // 저장 "요청"까지 끝났다는 신호
    });
}

void Zone::HandleReadyToSpawn(uint64_t sessionID, uint8_t* payload, uint16_t size)
{
    if (size < sizeof(REQ_ReadyToSpawnPacket))
        return;

    uint64_t playerID = reinterpret_cast<REQ_ReadyToSpawnPacket*>(payload)->playerID;

    // 중복 스폰 방지
    if (sessionToPlayer_.count(sessionID))
        return;
    // 이미 진행중이면 무시
    if (!spawnPending_.insert(sessionID).second)
        return;

    auto self = shared_from_this();

    GameDB::Instance().PushTask(playerID, [self, sessionID, playerID](mysqlx::Session& db) {
        PlayerRef player;
        std::exception_ptr error;
        try
        {
            auto row = db.sql(
                             "SELECT c.charID, c.name, cs.PosX, cs.PosY, cs.PosZ, cs.hp, cs.mp, cs.exp, cs.gold "
                             "FROM `character` c JOIN `character_state` cs "
                             "ON c.playerID = cs.playerID "
                             "WHERE c.playerID = ? AND c.deleteTime IS NULL")
                           .bind(playerID)
                           .execute()
                           .fetchOne();
            if (row)
            {
                uint32_t charID = row[0].get<uint32_t>();
                std::string name = row[1].get<std::string>();
                float x = row[2].get<float>(), y = row[3].get<float>(), z = row[4].get<float>();
                int hp = row[5].get<int>();
                int mp = row[6].get<int>();
                uint64_t exp = row[7].get<uint64_t>();
                uint64_t gold = row[8].get<uint64_t>();

                uint32_t level = LevelTemplate::Instance().LevelFromExp(exp);

                const CharData* charData = CharacterTemplate::Instance().GetData(charID);
                if (!charData)
                {
                    std::cerr << "[Spawn] 알 수 없는 캐릭터 ID: " << charID << std::endl;
                }
                else if (!StatTemplate::Instance().Get(charData->classType, level))
                {
                    std::cerr << "[Spawn] 알 수 없는 classType " << static_cast<int>(charData->classType)
                              << ", playerID " << playerID << std::endl;
                }
                else
                {
                    auto loaded = std::make_shared<Player>(
                        playerID, name, charID, charData->classType, charData->gender, x, y, z, hp, mp, exp, gold,
                        level);
                    loaded->SetSessionID(sessionID);

                    // 아이템 옵션 정보
                    std::unordered_map<uint64_t, std::vector<ItemOptionInfo>> optionsByItem;
                    mysqlx::SqlResult optRows =
                        db.sql(
                              "SELECT o.itemUID, o.statType, o.valueType, o.`value` FROM `item_option` o "
                              "JOIN `item` i ON i.itemUID = o.itemUID "
                              "WHERE i.playerID = ? ORDER BY o.itemUID, o.idx")
                            .bind(playerID)
                            .execute();

                    for (mysqlx::Row r : optRows)
                    {
                        uint64_t itemUID = r[0].get<uint64_t>();
                        StatType statType = static_cast<StatType>(r[1].get<uint32_t>());
                        ValueType valueType = static_cast<ValueType>(r[2].get<uint32_t>());
                        int32_t value = r[3].get<int32_t>();

                        optionsByItem[itemUID].push_back({statType, valueType, value});
                    }

                    // 2) 아이템
                    mysqlx::SqlResult items =
                        db.sql("SELECT itemUID, itemID, `count`, slot FROM `item` WHERE playerID = ?")
                            .bind(playerID)
                            .execute();

                    for (mysqlx::Row r : items)
                    {
                        const uint64_t itemUID = r[0].get<uint64_t>();
                        const uint32_t itemID = r[1].get<uint32_t>();
                        const uint32_t count = r[2].get<uint32_t>();
                        const uint16_t slot = static_cast<uint16_t>(r[3].get<uint32_t>());

                        std::vector<ItemOptionInfo> itemOptions;
                        auto it = optionsByItem.find(itemUID);
                        if (it != optionsByItem.end())
                            itemOptions = std::move(it->second);

                        bool loadedOk = false;
                        if (slot >= ZoneConst::EQUIP_SLOT_BASE)
                            loadedOk = loaded->LoadEquip(
                                slot - ZoneConst::EQUIP_SLOT_BASE, itemUID, itemID, std::move(itemOptions));
                        else
                            loadedOk =
                                loaded->GetInventory().LoadSlot(slot, itemUID, itemID, count, std::move(itemOptions));

                        if (!loadedOk)
                            std::cerr << "[Spawn] 아이템 로드 제외 playerID " << playerID << ", itemUID " << itemUID
                                      << ", itemID " << itemID << ", slot " << slot << ", count " << count << std::endl;
                    }

                    loaded->RecalcStat(); // 장비 반영 후
                    player = loaded;      // 인벤토리까지 다 읽었을 때만 넘김
                }
            }
        }
        catch (const mysqlx::Error& e)
        {
            std::cerr << "[Spawn] DB 로드 실패:" << e.what() << std::endl;
            error = std::current_exception();
        }

        self->Post([=]() {
            // true = HandleDisconnect에서 지워진거임
            if (self->spawnPending_.erase(sessionID) == 0)
                return;
            if (!player)
                return;

            // zone에 캐릭터가 이미 있으면 종료
            if (self->players_.count(playerID))
            {
                std::cerr << "[Spawn] 이미 Zone에 있는 캐릭터: " << playerID << std::endl;
                return;
            }

            self->Enter(player);
        });

        if (error)
            std::rethrow_exception(error);
    });
}

void Zone::RequestTick()
{
    if (tickPending_.exchange(true))
        return;

    auto self = shared_from_this();
    Post([self]() {
        self->tickPending_.store(false);
        self->Update();
    });
}

void Zone::Shutdown(std::function<void()> onDone)
{
    auto self = shared_from_this();
    Post([self]() { self->closed_ = true; });
    SaveAllAndClear(std::move(onDone));
}

void Zone::Update()
{
    // 존 서버 종료 중
    if (closed_)
        return;

    // 현재 시간
    auto now = std::chrono::steady_clock::now();
    // 경과 시간 (float 형식 = 초 단위)
    float dt = std::chrono::duration<float>(now - lastTick_).count();
    lastTick_ = now;

    // 틱 통계 측정 (부하 테스트용)
    const double gapMs = dt * 1000.0;

    dt = std::min(dt, ZoneConst::MAX_TICK_DT);

    for (auto& [uid, monster] : monsters_)
    {
        // 죽어 있으면 리스폰 시간 체크하여 리스폰 시킴
        if (monster->IsDead())
        {
            if (monster->CanRespawn(now))
                RespawnMonster(*monster);
            continue;
        }

        // 지속 효과 먼저 체크 (도트로 죽으면 틱 행동 없음)
        if (UpdateMonsterEffects(*monster, now))
            continue;

        // 몬스터 관련
        UpdateMonster(*monster, dt, now);
    }

    // 스킬 캐스팅
    UpdateCasting(now);

    // 플레이어 지속 효과(버프 / 디버프 / 도트)
    UpdatePlayerEffects(now);

    // 드롭 아이템 소멸
    UpdateDrops(now);

    // 플레이어 자동 회복 (1초마다 진행)
    regenTimer_ += dt;
    if (regenTimer_ >= ZoneConst::PLAYER_REGEN_INTERVAL_SEC)
    {
        regenTimer_ -= ZoneConst::PLAYER_REGEN_INTERVAL_SEC;
        RegenPlayers();
    }

    // 자동 저장 (10초마다 플레이어의 1/6씩)
    autoSaveTimer_ += dt;
    if (autoSaveTimer_ >= ZoneConst::AUTOSAVE_TICK_SEC)
    {
        autoSaveTimer_ -= ZoneConst::AUTOSAVE_TICK_SEC;
        AutoSaveTick();
    }

    // 파티원 스탯 동기화(0.5초마다, 바뀐 것만)
    partyStatTimer_ += dt;
    if (partyStatTimer_ >= ZoneConst::PARTY_STAT_INTERVAL_SEC)
    {
        partyStatTimer_ -= ZoneConst::PARTY_STAT_INTERVAL_SEC;
        FlushPartyStats();
    }

    // 부하 테스트용
    RecordTickStat(now, gapMs, dt);
}

void Zone::RegenPlayers()
{
    for (auto& [pid, player] : players_)
    {
        if (portalPending_.count(pid))
            continue;
        if (player->Regen(player->GetStat().hpRegen, player->GetStat().mpRegen))
        {
            RES_PlayerStatPacket pkt = MakeStatPacket(*player);
            BroadcastNear(CellOf(*player), &pkt, sizeof(pkt));
        }
    }
}

void Zone::AutoSaveTick()
{
    const uint32_t slice = autoSaveSlice_;
    autoSaveSlice_ = (autoSaveSlice_ + 1) % ZoneConst::AUTOSAVE_SLICES;

    for (auto& [playerID, player] : players_)
    {
        if (playerID % ZoneConst::AUTOSAVE_SLICES != slice)
            continue;

        if (portalPending_.count(playerID) || player->IsDead())
            continue;

        if (!player->ConsumeChanged())
            continue;

        GameDB::Instance().SaveCharacterProgressAsync(
            playerID, player->GetGold(), player->GetExp(), player->GetX(), player->GetY(), player->GetZ(),
            player->GetHp(), player->GetMp(), zoneID_);
    }
}

void Zone::RecordTickStat(std::chrono::steady_clock::time_point tickStart, double gapMs, float dt)
{
    using namespace std::chrono;
    const int64_t workUs = duration_cast<microseconds>(steady_clock::now() - tickStart).count();

    ++tickStatCount_;
    tickWorkSumUs_ += workUs;
    tickWorkMaxUs_ = std::max(tickWorkMaxUs_, workUs);
    tickGapMaxMs_ = std::max(tickGapMaxMs_, gapMs);

    tickStatTimer_ += dt;
    if (tickStatTimer_ < ZoneConst::TICK_STAT_INTERVAL_SEC)
        return;

    size_t aliveMonsters = 0;
    for (const auto& [uid, m] : monsters_)
        if (!m->IsDead())
            ++aliveMonsters;

    // 여러 존 스레드가 동시에 찍으므로 한 줄로 만들어 한 번에 출력
    std::string line = "[Tick] zone " + std::to_string(zoneID_) + "-" + std::to_string(channelID_) + " | 플레이어 " +
                       std::to_string(players_.size()) + ", 몬스터 " + std::to_string(aliveMonsters) + "/" +
                       std::to_string(monsters_.size()) + " | 처리 평균 " +
                       std::to_string(tickWorkSumUs_ / tickStatCount_) + "us, 최대 " + std::to_string(tickWorkMaxUs_) +
                       "us | 틱 간격 최대 " + std::to_string(static_cast<int>(tickGapMaxMs_)) + "ms" + " | 클라 패킷 " +
                       std::to_string(pktCount_) + "개, 큐 대기 평균 " +
                       std::to_string(pktCount_ ? pktWaitSumUs_ / static_cast<int64_t>(pktCount_) / 1000 : 0) +
                       "ms, 최대 " + std::to_string(pktWaitMaxUs_ / 1000) + "ms\n";
    std::cout << line;

    tickStatTimer_ = 0.f;
    tickStatCount_ = 0;
    tickWorkSumUs_ = 0;
    tickWorkMaxUs_ = 0;
    tickGapMaxMs_ = 0.0;
    pktCount_ = 0;     // 추가
    pktWaitSumUs_ = 0; // 추가
    pktWaitMaxUs_ = 0; // 추가
}
