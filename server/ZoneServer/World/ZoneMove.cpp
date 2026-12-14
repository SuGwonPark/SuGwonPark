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

// 플레이어 이동 검증, 포탈 이동

void Zone::HandleMove(uint64_t playerID, float x, float y, float z)
{
    if (portalPending_.count(playerID))
        return; // 포탈 저장 중에는 위치를 고정

    auto it = players_.find(playerID);
    if (it == players_.end())
        return;

    PlayerRef& player = it->second;
    if (player->IsDead())
        return;

    MovePacket pkt{};
    pkt.header.size = sizeof(MovePacket);
    pkt.header.id = PKT_S_MOVE;
    pkt.playerID = playerID;

    // 이동 전 칸
    const AoiCell from = CellOf(*player);

    if (!player->TryMove(x, y, z, player->GetStat().moveSpeed))
    {
        // 비정상적인 움직임 감지 현재 포지션값을 넘긴다
        pkt.x = player->GetX();
        pkt.y = player->GetY();
        pkt.z = player->GetZ();
        SendTo(player, &pkt, sizeof(pkt));
        return;
    }

    // 이동 완료 후 칸
    pkt.x = x;
    pkt.y = y;
    pkt.z = z;

    // 캐스팅 중 움직일 경우 캐스팅 종료
    if (const CastingInfo* c = player->GetCasting())
    {
        if (!Math::IsWithinRangeXZ(c->startX, c->startZ, x, z, ZoneConst::CAST_MOVE_EPSILON))
            CancelCasting(player, CastCancelReason::Moved);
    }

    // 칸이 바뀌었으면 등장/퇴장 처리
    const AoiCell to = CellOf(*player);
    // 플레이어, 이전 칸, 현재 칸 전달하여 시야 등장/퇴장 처리
    OnPlayerCellChanged(player, from, to);

    // 주변 유저에게만 전달
    BroadcastNear(to, &pkt, sizeof(pkt), playerID);
}

void Zone::HandlePortal(uint64_t playerID, uint32_t portalID)
{
    auto it = players_.find(playerID);
    if (it == players_.end())
        return;

    const PortalData* portalData = PortalTemplate::Instance().GetData(portalID);
    if (!portalData)
        return;

    // 이미 포탈 처리 중이면 무시
    if (!portalPending_.insert(playerID).second)
        return;

    PlayerRef player = it->second;
    const uint64_t sessionID = player->GetSessionID();

    auto self = shared_from_this();

    GameDB::Instance().SaveCharacterProgressAsync(
        playerID, player->GetGold(), player->GetExp(), portalData->destX, portalData->destY, portalData->destZ,
        player->GetHp(), player->GetMp(), portalData->destZoneID,
        // 콜백 DB 스레드에서 실행
        [self, sessionID, playerID, portalData](bool ok) {
            self->Post([=]() {
                // 포탈 로딩 종료
                self->portalPending_.erase(playerID);
                if (!ok)
                    return;

                auto it = self->players_.find(playerID);
                if (it == self->players_.end() || it->second->GetSessionID() != sessionID)
                    return;

                // 1. Zone 월드에서 서버 제거 (추가 피격/상호작용 방지)
                self->Leave(playerID);

                RES_ZoneLeaveCompletedPacket ackPkt{};
                ackPkt.header.size = sizeof(ackPkt);
                ackPkt.header.id = PKT_S_ZONE_LEAVE_COMPLETED;
                ackPkt.playerID = playerID;
                ackPkt.nextZoneID = portalData->destZoneID;

                GatewaySession::GetInstance()->SendToClient(
                    sessionID, self->zoneID_, self->channelID_, &ackPkt, sizeof(ackPkt));
            });
        });
}

void Zone::HandlePortalRequest(const PlayerRef& player, uint32_t portalID)
{
    if (player->IsDead())
        return;

    const PortalData* portal = PortalTemplate::Instance().Find(zoneID_, portalID);
    if (!portal)
        return; // zone에 세팅되어 있지 않은 포탈

    // 포탈 근처에서 사용한건지 체크
    if (!Math::IsWithinRange3D(
            player->GetX(), player->GetY(), player->GetZ(), portal->x, portal->y, portal->z, portal->radius))
        return;

    // 포탈 이동으로 캐스팅 종료 처리
    CancelCasting(player, CastCancelReason::Left);

    HandlePortal(player->GetPlayerID(), portal->portalID);
}
