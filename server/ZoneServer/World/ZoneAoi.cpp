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

// 시야(AOI) 격자: 칸 계산, 주변 대상 수집, 등장/퇴장 처리

// 플레이어 칸 반환
AoiCell Zone::CellOf(const Player& player) const
{
    return playerGrid_.ToCell(player.GetX(), player.GetZ());
}

// 몬스터가 있는 칸을 반환
AoiCell Zone::CellOf(const Monster& monster) const
{
    return monsterGrid_.ToCell(monster.GetX(), monster.GetZ());
}

void Zone::CollectPlayers(const std::vector<AoiCell>& cells, uint64_t exceptPlayerID, std::vector<PlayerRef>& out) const
{
    for (const AoiCell& cell : cells)
    {
        playerGrid_.ForEachInCell(cell, [&](uint64_t id) {
            if (id == exceptPlayerID)
                return;
            auto it = players_.find(id);
            if (it != players_.end())
                out.push_back(it->second);
        });
    }
}

void Zone::SendSpawns(const PlayerRef& to, const std::vector<PlayerRef>& list)
{
    if (list.empty())
        return;

    std::vector<PlayerInfo> infos;
    infos.reserve(list.size());
    for (const PlayerRef& p : list)
        infos.push_back(ToInfo(*p));

    RES_SpawnPacket header{};
    header.header.id = PKT_S_SPAWN;
    header.count = static_cast<uint16_t>(infos.size());
    if (SendBufferRef buf = SendBufferManager::MakeList(header, infos))
        SendTo(to, buf->Buffer(), static_cast<uint16_t>(buf->AllocSize()));
}

void Zone::SpawnPlayerTo(const PlayerRef& player, const std::vector<PlayerRef>& viewers)
{
    if (viewers.empty())
        return;

    std::vector<PlayerInfo> me{ToInfo(*player)};
    RES_SpawnPacket header{};
    header.header.id = PKT_S_SPAWN;
    header.count = 1;
    if (SendBufferRef buf = SendBufferManager::MakeList(header, me))
        MulticastTo(viewers, buf->Buffer(), static_cast<uint16_t>(buf->AllocSize()));
}

void Zone::DespawnPlayerTo(uint64_t playerID, const std::vector<PlayerRef>& viewers)
{
    RES_DespawnPacket pkt{};
    pkt.header.id = PKT_S_DESPAWN;
    pkt.header.size = sizeof(pkt);
    pkt.playerID = playerID;
    MulticastTo(viewers, &pkt, sizeof(pkt));
}

// cell 이동 시 가시 처리 (등장/퇴장) move:이동 전 위치, to : 이동 후 위치
void Zone::OnPlayerCellChanged(const PlayerRef& player, AoiCell from, AoiCell to)
{
    if (from == to)
        return;

    const uint64_t playerID = player->GetPlayerID();
    playerGrid_.Move(playerID, from, to);

    // 새로 보이게 된 칸(enteredCells) / 안 보이게 된 칸(leftCells)
    std::vector<AoiCell> enteredCells, leftCells;
    AoiGrid::DiffNear(from, to, enteredCells, leftCells);

    std::vector<PlayerRef> appeared, disappeared;
    // 새로 보이게 된 사람 <-> 나
    CollectPlayers(enteredCells, playerID, appeared);

    // 안 보이게 된 사람 <-> 나
    CollectPlayers(leftCells, playerID, disappeared);

    // 나에게 새로 보이게 된 사람들을 스폰
    SendSpawns(player, appeared);
    // 나를 새로 보이게 된 사람들에게 스폰
    SpawnPlayerTo(player, appeared);

    for (const PlayerRef& other : disappeared)
    {
        RES_DespawnPacket pkt{};
        pkt.header.id = PKT_S_DESPAWN;
        pkt.header.size = sizeof(pkt);
        pkt.playerID = other->GetPlayerID();
        SendTo(player, &pkt, sizeof(pkt));
    }

    // 나를 안 보이게 된 사람들에게서 퇴장 처리
    DespawnPlayerTo(playerID, disappeared);

    // 몬스터: 새로 보이는 칸 → 등장, 안 보이게 된 칸 → 퇴장 (나에게만)
    std::vector<Monster*> monstersIn, monstersOut;
    // 범위 안에 몬스터 등장
    CollectMonsters(enteredCells, monstersIn);
    SendMonsterSpawns(player, monstersIn);

    //  범위 밖의 몬스터 제거
    CollectMonsters(leftCells, monstersOut);
    DespawnMonstersTo(player, monstersOut);

    // 드롭 아이템 :: 새로 보이는 칸 등장, 안보이게 된 칸 제거
    SendDropSpawns(player, enteredCells, std::chrono::steady_clock::now());
    SendDropDespawns(player, leftCells);
}

void Zone::CollectMonsters(const std::vector<AoiCell>& cells, std::vector<Monster*>& out) const
{
    for (const AoiCell& cell : cells)
    {
        monsterGrid_.ForEachInCell(cell, [&](uint64_t id) {
            auto it = monsters_.find(id);
            if (it != monsters_.end())
                out.push_back(it->second.get());
        });
    }
}

void Zone::SendMonsterSpawns(const PlayerRef& to, const std::vector<Monster*>& list)
{
    if (list.empty())
        return;

    std::vector<MonsterInfo> infos;
    infos.reserve(list.size());
    for (Monster* monster : list)
    {
        infos.push_back(ToInfo(*monster));
    }

    RES_MonsterSpawnPacket pkt{};
    pkt.header.id = PKT_S_MONSTER_SPAWN;
    pkt.header.size = sizeof(pkt);
    pkt.count = static_cast<uint16_t>(infos.size());
    if (SendBufferRef buf = SendBufferManager::MakeList(pkt, infos))
        SendTo(to, buf->Buffer(), static_cast<uint16_t>(buf->AllocSize()));
}

void Zone::DespawnMonstersTo(const PlayerRef& to, const std::vector<Monster*>& list)
{
    for (Monster* monster : list)
    {
        RES_MonsterDespawnPacket pkt{};
        pkt.header.id = PKT_S_MONSTER_DESPAWN;
        pkt.header.size = sizeof(pkt);
        pkt.monsterUID = monster->GetMonsterUID();
        SendTo(to, &pkt, sizeof(pkt));
    }
}

void Zone::OnMonsterCellChanged(Monster& monster, AoiCell from, AoiCell to)
{
    if (from == to)
        return;

    const uint64_t uid = monster.GetMonsterUID();
    monsterGrid_.Move(uid, from, to);

    std::vector<AoiCell> enteredCells, leftCells;
    AoiGrid::DiffNear(from, to, enteredCells, leftCells);

    std::vector<PlayerRef> viewersIn, viewersOut;
    CollectPlayers(enteredCells, 0, viewersIn);
    CollectPlayers(leftCells, 0, viewersOut);

    // 새로 보게 된 사람들에게 등장
    if (!viewersIn.empty())
    {
        RES_MonsterSpawnPacket pkt{};
        pkt.header.id = PKT_S_MONSTER_SPAWN;
        pkt.count = 1;
        std::vector<MonsterInfo> one{ToInfo(monster)};
        if (SendBufferRef buf = SendBufferManager::MakeList(pkt, one))
            MulticastTo(viewersIn, buf->Buffer(), static_cast<uint16_t>(buf->AllocSize()));
    }

    // 못 보게 된 사람들에게 퇴장
    RES_MonsterDespawnPacket pkt{};
    pkt.header.id = PKT_S_MONSTER_DESPAWN;
    pkt.header.size = sizeof(pkt);
    pkt.monsterUID = uid;
    MulticastTo(viewersOut, &pkt, sizeof(pkt));
}
