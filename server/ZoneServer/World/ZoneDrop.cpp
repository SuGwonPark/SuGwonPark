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

// 필드 드롭: 데이터는 DropSystem(drops_)이 들고 있고, 여기서는 패킷 전송과 줍기 검증

uint64_t Zone::SpawnDrop(
    uint32_t itemID,
    uint32_t count,
    float x,
    float y,
    float z,
    const DropOwner& owner,
    std::chrono::steady_clock::time_point now)
{
    // 위치 흩뿌림
    const float dx = x + Random::Float(-ZoneConst::DROP_SCATTER, ZoneConst::DROP_SCATTER);
    const float dz = z + Random::Float(-ZoneConst::DROP_SCATTER, ZoneConst::DROP_SCATTER);

    const DropItem& d = drops_.Add(itemID, count, dx, y, dz, owner, now);
    const AoiCell cell = drops_.CellOf(d);
    
    RES_DropSpawnPacket pkt{};
    pkt.header.id = PKT_S_DROP_SPAWN;
    pkt.count = 1;
    std::vector<DropInfo> one{ToInfo(d, now)};

    // 범위내 모든 유저에 전달
    if (SendBufferRef buf = SendBufferManager::MakeList(pkt, one))
        BroadcastNear(cell, buf->Buffer(), static_cast<uint16_t>(buf->AllocSize()));

    return d.dropUID;
}

// 드롭 아이템 삭제 정보 근처 유저들에게 전달
void Zone::RemoveDrop(uint64_t dropUID)
{
    AoiCell cell{};
    // 실제로 데이터에서 삭제
    if (!drops_.Remove(dropUID, cell))
        return;

    // 아이템 근처 유저에 디스폰 알리기 위해
    RES_DropDespawnPacket pkt{};
    pkt.header.id = PKT_S_DROP_DESPAWN;
    pkt.header.size = sizeof(pkt);
    pkt.dropUID = dropUID;
    BroadcastNear(cell, &pkt, sizeof(pkt));
}

void Zone::UpdateDrops(std::chrono::steady_clock::time_point now)
{
    std::vector<uint64_t> expired;
    drops_.CollectExpired(now, expired);

    for (uint64_t uid : expired)
    {
        RemoveDrop(uid);
    }
}

// 드롭 아이템 정보 전달
void Zone::SendDropSpawns(
    const PlayerRef& to, const std::vector<AoiCell>& cells, std::chrono::steady_clock::time_point now)
{
    std::vector<DropInfo> infos;
    drops_.ForEachInCells(cells, [&](const DropItem& d) { infos.push_back(ToInfo(d, now)); });

    if (infos.empty())
        return;

    RES_DropSpawnPacket pkt{};
    pkt.header.id = PKT_S_DROP_SPAWN;
    pkt.count = static_cast<uint16_t>(infos.size());
    if (SendBufferRef buf = SendBufferManager::MakeList(pkt, infos))
        SendTo(to, buf->Buffer(), static_cast<uint16_t>(buf->AllocSize()));
}

void Zone::SendDropDespawns(const PlayerRef& to, const std::vector<AoiCell>& cells)
{
    drops_.ForEachInCells(cells, [&](const DropItem& d) {
        RES_DropDespawnPacket pkt{};
        pkt.header.id = PKT_S_DROP_DESPAWN;
        pkt.header.size = sizeof(pkt);
        pkt.dropUID = d.dropUID;
        SendTo(to, &pkt, sizeof(pkt));
    });
}

// 드롭된 아이템 획득
void Zone::HandlePickup(const PlayerRef& player, uint64_t dropUID)
{
    auto fail = [&](PickupFailReason reason) {
        RES_PickupFailPacket pkt{};
        pkt.header.id = PKT_S_PICKUP_FAIL;
        pkt.header.size = sizeof(pkt);
        pkt.dropUID = dropUID;
        pkt.reason = reason;
        SendTo(player, &pkt, sizeof(pkt));
    };

    if (portalPending_.count(player->GetPlayerID()))
        return;
    if (player->IsDead())
        return fail(PickupFailReason::Dead);

    const DropItem* found = drops_.Find(dropUID);
    if (!found)
        return fail(PickupFailReason::NotFound);

    const DropItem& d = *found;

    const float range = ZoneConst::PICKUP_RANGE + ZoneConst::ATTACK_RANGE_TOLERANCE;
    if (!Math::IsWithinRange3D(player->GetX(), player->GetY(), player->GetZ(), d.x, d.y, d.z, range))
        return fail(PickupFailReason::TooFar);

    const auto now = std::chrono::steady_clock::now();
    // 본인만 주울수 있는 시간
    if (!DropSystem::HasPickupRight(d, player->GetPlayerID(), GetPartyID(player->GetPlayerID()), now))
        return fail(PickupFailReason::NotOwner);

    // 아이템 획득 공간 부족
    if (!player->GetInventory().CanAdd(d.itemID, d.count))
        return fail(PickupFailReason::InventoryFull);

    std::vector<uint16_t> changedSlots;
    player->GetInventory().Add(d.itemID, d.count, changedSlots);
    CommitInventoryChange(player, changedSlots);

    RemoveDrop(dropUID);
}
