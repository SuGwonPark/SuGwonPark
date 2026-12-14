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

// 인벤토리 변경 저장/전송, 아이템 사용/버리기, 장비 착용/해제

void Zone::CommitInventoryChange(
    const PlayerRef& player, std::vector<uint16_t>& changedSlots, const std::vector<uint64_t>& removedUIDs)
{
    if (changedSlots.empty())
        return;

    // 같은 칸이 여러 번 바뀔 수 있음 - 동일 슬롯의 경우 1개만 남기고 삭제
    std::sort(changedSlots.begin(), changedSlots.end());
    changedSlots.erase(std::unique(changedSlots.begin(), changedSlots.end()), changedSlots.end());

    const uint64_t playerID = player->GetPlayerID();

    // count가 0인 아이템 삭제
    for (uint64_t uid : removedUIDs)
    {
        GameDB::Instance().DeleteItemAsync(playerID, uid);
    }

    const Inventory& inven = player->GetInventory();
    for (uint16_t slot : changedSlots)
    {
        const InventoryItemData& data = inven.GetSlot(slot);
        if (data.IsEmpty())
            continue;

        GameDB::Instance().SaveItemAsync(
            player->GetPlayerID(), data.itemUID, data.itemID, data.count, slot, data.options);
    }

    std::vector<InventorySlotInfo> infos;
    inven.Collect(changedSlots, infos);

    RES_InventoryUpdatePacket pkt{};
    pkt.header.id = PKT_S_INVENTORY_UPDATE;
    pkt.header.size = sizeof(pkt);
    pkt.count = static_cast<uint16_t>(infos.size());
    if (SendBufferRef buf = SendBufferManager::GetInstance()->MakeList(pkt, infos))
        SendTo(player, buf->Buffer(), static_cast<uint16_t>(buf->AllocSize()));
}

void Zone::HandleUseItem(const PlayerRef& player, uint32_t itemID)
{
    auto fail = [&](UseItemFailReason reason) {
        RES_UseItemFailPacket pkt{};
        pkt.header.id = PKT_S_USE_ITEM_FAIL;
        pkt.header.size = sizeof(pkt);
        pkt.itemID = itemID;
        pkt.reason = reason;
        SendTo(player, &pkt, sizeof(pkt));
    };

    if (portalPending_.count(player->GetPlayerID()))
        return;

    const int16_t found = player->GetInventory().FindSmallestStack(itemID);
    if (found < 0)
        return fail(UseItemFailReason::InvalidItem);

    const uint16_t slot = static_cast<uint16_t>(found);
    const InventoryItemData& s = player->GetInventory().GetSlot(slot);

    if (s.IsEmpty() || s.itemID != itemID)
        return fail(UseItemFailReason::InvalidItem);

    const ItemData* item = ItemTemplate::Instance().GetData(s.itemID);
    if (!item || item->itemType != ItemType::Consumable)
        return fail(UseItemFailReason::InvalidItem);
    if (player->GetLevel() < item->requiredLevel)
        return fail(UseItemFailReason::LevelTooLow);
    if (item->useSkillID == 0)
        return fail(UseItemFailReason::NotEffect);
    if (item->classType != ClassType::None && item->classType != player->GetClassType())
        return fail(UseItemFailReason::WrongClass);

    // 아이템은 공용 아이템만 사용
    const SkillData* skill = SkillTemplate::Instance().GetData(ClassType::None, item->useSkillID);
    const std::vector<SkillEffectData>* effects =
        skill ? SkillEffectTemplate::Instance().GetGroup(skill->effectGroupID) : nullptr;
    if (!effects)
        return fail(UseItemFailReason::NotEffect);

    bool revive = false;
    for (const SkillEffectData& e : *effects)
    {
        if (e.effectType == SkillEffectType::Revive)
            revive = true;
        else if (
            e.effectType != SkillEffectType::HealHp && e.effectType != SkillEffectType::HealMp &&
            e.effectType != SkillEffectType::Buff)
            return fail(UseItemFailReason::NotUsable);
    }

    if (revive && !player->IsDead())
        return fail(UseItemFailReason::NotDead);
    if (!revive && player->IsDead())
        return fail(UseItemFailReason::Dead);

    // ================ 쿨타임 -> 소모 -> 효과 처리
    const auto now = std::chrono::steady_clock::now();
    if (!player->IsSkillReady(skill->skillID, now))
        return fail(UseItemFailReason::Cooldown);

    player->StartSkillCooldown(skill->skillID, now, skill->cooldownMs);

    std::vector<uint16_t> changedSlots = {slot};
    std::vector<uint64_t> removedUIDs;
    player->GetInventory().Remove(slot, 1, removedUIDs);

    // 회복 / 버프 / 부활
    ApplyPlayerEffects(player, player->GetPlayerID(), player->GetStat(), *effects, now);

    // 인벤토리 갱신
    CommitInventoryChange(player, changedSlots, removedUIDs);
}

void Zone::HandleDestoryItem(const PlayerRef& player, uint16_t slot, uint64_t itemUID, uint32_t count)
{
    if (portalPending_.count(player->GetPlayerID()))
        return;
    if (slot >= Inventory::SLOT_COUNT)
        return;

    const InventoryItemData& s = player->GetInventory().GetSlot(slot);
    if (s.IsEmpty() || s.itemUID != itemUID)
        return;

    std::vector<uint16_t> changedSlots = {slot};
    std::vector<uint64_t> removedUIDs;
    if (!player->GetInventory().Remove(slot, count, removedUIDs))
        return;

    CommitInventoryChange(player, changedSlots, removedUIDs);
}

void Zone::HandleEquip(const PlayerRef& player, uint64_t itemUID)
{
    auto fail = [&](EquipFailReason reason) {
        RES_EquipFailPacket pkt{};
        pkt.header.id = PKT_S_EQUIP_FAIL;
        pkt.header.size = sizeof(pkt);
        pkt.reason = reason;
        SendTo(player, &pkt, sizeof(pkt));
    };

    if (portalPending_.count(player->GetPlayerID()))
        return;

    Inventory& inv = player->GetInventory();
    const int32_t found = inv.FindSlot(itemUID);
    if (found < 0)
        return fail(EquipFailReason::InvalidItem);

    const uint16_t slotID = static_cast<uint16_t>(found);

    const ItemData* item = ItemTemplate::Instance().GetData(inv.GetSlot(slotID).itemID);
    if (!item || item->itemType != ItemType::Equip || item->equipSlotType == EquipSlotType::None)
        return fail(EquipFailReason::NotEquip);
    if (player->GetLevel() < item->requiredLevel)
        return fail(EquipFailReason::LevelTooLow);
    if (item->classType != ClassType::None && item->classType != player->GetClassType())
        return fail(EquipFailReason::WrongClass);

    const EquipSlotType est = item->equipSlotType;

    // ========= 확정 구간 : 인벤토리에서 꺼내서 장착, 기존 장비는 같은 칸으로
    player->SwapEquip(slotID, est, inv.Take(slotID));

    // DB: 장착한 장비는 장착 칸 슬롯으로 저장
    const InventoryItemData& equipItem = player->GetEquip(est);
    GameDB::Instance().SaveItemAsync(
        player->GetPlayerID(), equipItem.itemUID, equipItem.itemID, equipItem.count,
        static_cast<uint16_t>(ZoneConst::EQUIP_SLOT_BASE + static_cast<uint16_t>(est)), equipItem.options);

    std::vector<uint16_t> changedSlots{slotID};
    CommitInventoryChange(player, changedSlots);

    OnEquipChanged(player, est);
}

void Zone::HandleUnequip(const PlayerRef& player, EquipSlotType est)
{
    auto fail = [&](EquipFailReason reason) {
        RES_EquipFailPacket pkt{};
        pkt.header.id = PKT_S_EQUIP_FAIL;
        pkt.header.size = sizeof(pkt);
        pkt.reason = reason;
        SendTo(player, &pkt, sizeof(pkt));
    };

    if (portalPending_.count(player->GetPlayerID()))
        return;

    const size_t idx = static_cast<size_t>(est);
    if (idx == 0 || idx >= static_cast<size_t>(EquipSlotType::Max))
        return fail(EquipFailReason::InvalidItem);
    if (player->GetEquip(est).IsEmpty())
        return fail(EquipFailReason::EmptySlot);

    Inventory& inv = player->GetInventory();
    const int32_t found = inv.FindEmpty();
    if (found < 0)
        return fail(EquipFailReason::InventoryFull);
    const uint16_t slotID = static_cast<uint16_t>(found);

    // ===== 확정: 장착 칸 → 빈 인벤 칸 =====
    player->SwapEquip(slotID, est, InventoryItemData{});

    // 장착 해제한 아이템을 인벤 칸 번호로 다시 저장 + 알림
    std::vector<uint16_t> changedSlots{slotID};
    CommitInventoryChange(player, changedSlots);

    OnEquipChanged(player, est);
}

void Zone::OnEquipChanged(const PlayerRef& player, EquipSlotType est)
{
    player->RecalcStat();

    std::vector<InventorySlotInfo> one{ToSlotInfo(static_cast<uint16_t>(est), player->GetEquip(est))};
    RES_EquipmentPacket eq{};
    eq.header.id = PKT_S_EQUIPMENT;
    eq.count = one.size();
    if (SendBufferRef buf = SendBufferManager::MakeList(eq, one))
        SendTo(player, buf->Buffer(), buf->AllocSize());

    // 주변에 내 정보 전달 (외형 정보)
    const AoiCell cell = CellOf(*player);

    RES_EquipChangedPacket ch{};
    ch.header.id = PKT_S_EQUIP_CHANGED;
    ch.header.size = sizeof(ch);
    ch.playerID = player->GetPlayerID();
    ch.equipSlot = est;
    ch.itemID = player->GetEquip(est).itemID;
    BroadcastNear(cell, &ch, sizeof(ch));

    // 나한태 내 스탯 전달 + 주변에 내 Hp,Mp 정보 전달
    OnPlayerStatChanged(player);
}
