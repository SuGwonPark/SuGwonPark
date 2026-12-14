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

// 클라이언트 패킷 분기 (Gateway에서 온 패킷 → 각 Handle 함수)

void Zone::HandleClientPacket(uint64_t sessionID, uint8_t* payload, uint16_t size)
{
    if (size < sizeof(PacketHeader))
        return;

    std::vector<uint8_t> copied(payload, payload + size);

    auto self = shared_from_this();
    const auto enqueuedAt = std::chrono::steady_clock::now();
    Post([self, sessionID, copied = std::move(copied), enqueuedAt]() mutable {
        if (self->closed_)
            return; // 존 종료 중이면 무시

        { // 추가: 큐에서 기다린 시간
            const int64_t waitUs =
                std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - enqueuedAt)
                    .count();
            ++self->pktCount_;
            self->pktWaitSumUs_ += waitUs;
            self->pktWaitMaxUs_ = std::max(self->pktWaitMaxUs_, waitUs);
        }

        PacketHeader* header = reinterpret_cast<PacketHeader*>(copied.data());

        switch (header->id)
        {
                // 스폰 준비
            case PKT_C_READY_TO_SPAWN: {
                self->HandleReadyToSpawn(sessionID, copied.data(), static_cast<uint16_t>(copied.size()));
                break;
            }
                // 캐릭터 이동
            case PKT_C_MOVE: {
                if (copied.size() < sizeof(MovePacket))
                    return;

                auto it = self->sessionToPlayer_.find(sessionID);
                // 아직 Enter 안 한 세션이 이동 패킷 보냄 -> 무시
                if (it == self->sessionToPlayer_.end())
                    return;

                auto* move = reinterpret_cast<MovePacket*>(copied.data());

                self->HandleMove(it->second->GetPlayerID(), move->x, move->y, move->z);
                break;
            }
                // 포탈 이동
            case PKT_C_PORTAL: {
                if (copied.size() < sizeof(REQ_PortalPacket))
                    return;

                auto it = self->sessionToPlayer_.find(sessionID);
                if (it == self->sessionToPlayer_.end())
                    return;

                auto* req = reinterpret_cast<REQ_PortalPacket*>(copied.data());
                self->HandlePortalRequest(it->second, req->portalID);
                break;
            }

            case PKT_C_ATTACK: {
                if (copied.size() < sizeof(REQ_AttackPacket))
                    return;

                auto it = self->sessionToPlayer_.find(sessionID);
                if (it == self->sessionToPlayer_.end())
                    return;

                auto* req = reinterpret_cast<REQ_AttackPacket*>(copied.data());
                self->HandleAttack(it->second, req->targetType, req->targetUID, req->dirX, req->dirZ);
                break;
            }

            case PKT_C_REVIVE: {
                auto it = self->sessionToPlayer_.find(sessionID);
                if (it == self->sessionToPlayer_.end())
                    return;
                self->HandleRevive(it->second);
                break;
            }

            case PKT_C_SKILL_CAST: {
                if (copied.size() < sizeof(REQ_SkillCastPacket))
                    return;

                auto it = self->sessionToPlayer_.find(sessionID);
                if (it == self->sessionToPlayer_.end())
                    return;

                auto* req = reinterpret_cast<REQ_SkillCastPacket*>(copied.data());
                self->HandleSkillCast(it->second, *req);
                break;
            }
            case PKT_C_PICKUP: {
                if (copied.size() < sizeof(REQ_PickupPacket))
                    return;

                auto it = self->sessionToPlayer_.find(sessionID);
                if (it == self->sessionToPlayer_.end())
                    return;

                auto* req = reinterpret_cast<REQ_PickupPacket*>(copied.data());
                self->HandlePickup(it->second, req->dropUID);
                break;
            }
            case PKT_C_USE_ITEM: {
                if (copied.size() < sizeof(REQ_UseItemPacket))
                    return;

                auto it = self->sessionToPlayer_.find(sessionID);
                if (it == self->sessionToPlayer_.end())
                    return;

                auto* req = reinterpret_cast<REQ_UseItemPacket*>(copied.data());
                self->HandleUseItem(it->second, req->itemID);
                break;
            }
            case PKT_C_DESTROY_ITEM: {
                if (copied.size() < sizeof(REQ_DestroyItemPacket))
                    return;

                auto it = self->sessionToPlayer_.find(sessionID);
                if (it == self->sessionToPlayer_.end())
                    return;

                auto* req = reinterpret_cast<REQ_DestroyItemPacket*>(copied.data());
                self->HandleDestoryItem(it->second, req->slot, req->itemUID, req->count);
                break;
            }
            case PKT_C_EQUIP: {
                if (copied.size() < sizeof(REQ_EquipPacket))
                    return;

                auto it = self->sessionToPlayer_.find(sessionID);
                if (it == self->sessionToPlayer_.end())
                    return;

                auto* req = reinterpret_cast<REQ_EquipPacket*>(copied.data());
                self->HandleEquip(it->second, req->itemUID);
                break;
            }
            case PKT_C_UNEQUIP: {
                if (copied.size() < sizeof(REQ_UnequipPacket))
                    return;

                auto it = self->sessionToPlayer_.find(sessionID);
                if (it == self->sessionToPlayer_.end())
                    return;

                auto* req = reinterpret_cast<REQ_UnequipPacket*>(copied.data());
                self->HandleUnequip(it->second, req->equipSlot);
                break;
            }
            default:
                break;
        }
    });
}
