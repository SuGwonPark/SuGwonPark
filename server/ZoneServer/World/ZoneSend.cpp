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

// 패킷 전송 도우미 (단일/주변/멀티캐스트), 스탯 브로드캐스트

void Zone::SendPlayerStat(const PlayerRef& to, const PlayerRef& player)
{
    RES_PlayerStatPacket pkt = MakeStatPacket(*player);
    SendTo(to, &pkt, sizeof(pkt));
}

// 범위 상관없이 존 전체에서 전달할 사항이 있을시 사용
void Zone::BroadCast(const void* data, uint16_t size, uint64_t exceptPlayerID)
{
    std::vector<uint64_t> sessionIDs;
    sessionIDs.reserve(players_.size());
    for (auto& [id, p] : players_)
    {
        if (id == exceptPlayerID)
            continue;
        sessionIDs.push_back(p->GetSessionID());
    }
    GatewaySession::GetInstance()->MulticastToClients(sessionIDs, zoneID_, channelID_, data, size);
}

void Zone::SendTo(const PlayerRef& player, const void* data, uint16_t size)
{
    GatewaySession::GetInstance()->SendToClient(player->GetSessionID(), zoneID_, channelID_, data, size);
}

// 범위 내 유저에게만 전달
void Zone::BroadcastNear(AoiCell center, const void* data, uint16_t size, uint64_t exceptPlayerID)
{
    std::vector<AoiCell> cells;
    AoiGrid::NearCells(center, cells);

    std::vector<PlayerRef> targets;
    // exceptPlayerID제외 근처 플레이어 수집
    CollectPlayers(cells, exceptPlayerID, targets);

    MulticastTo(targets, data, size);
}

void Zone::MulticastTo(const std::vector<PlayerRef>& targets, const void* data, uint16_t size)
{
    if (targets.empty())
        return;

    std::vector<uint64_t> sessionIDs;
    sessionIDs.reserve(targets.size());
    for (const PlayerRef& player : targets)
    {
        sessionIDs.push_back(player->GetSessionID());
    }
    GatewaySession::GetInstance()->MulticastToClients(sessionIDs, zoneID_, channelID_, data, size);
}

void Zone::BroadcastCastCancel(const Player& player, uint32_t skillID, CastCancelReason reason)
{
    RES_SkillCastCancelPacket pkt{};
    pkt.header.id = PKT_S_SKILL_CAST_CANCEL;
    pkt.header.size = sizeof(pkt);
    pkt.casterID = player.GetPlayerID();
    pkt.skillID = skillID;
    pkt.reason = reason;
    BroadcastNear(CellOf(player), &pkt, sizeof(pkt));
}
void Zone::OnPlayerStatChanged(const PlayerRef& player)
{
    RES_MyStatPacket st = MakeMyStatPacket(*player);
    SendTo(player, &st, sizeof(st));
    BroadcastPlayerStat(player);
}

void Zone::BroadcastPlayerStat(const PlayerRef& player)
{
    RES_PlayerStatPacket pkt = MakeStatPacket(*player);
    BroadcastNear(CellOf(*player), &pkt, sizeof(pkt));
}
