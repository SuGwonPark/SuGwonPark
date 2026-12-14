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

// 몬스터 AI(대기/추적/공격/복귀), 이동, 리스폰

void Zone::UpdateMonster(Monster& monster, float dt, std::chrono::steady_clock::time_point now)
{
    if (monster.IsDead())
        return;

    const MonsterData& data = monster.GetData();
    const float step = monster.GetMoveSpeed() * dt; // 틱에 따른 갈 수 있는 거리
    bool moved = false;

    // 몬스터 상태에 따른 행동
    switch (monster.GetState())
    {
        case MonsterState::Idle: {
            // 플레이어 타깃 체크
            if (PlayerRef target = FindNearestPlayer(monster, data.ai.aggroRange))
                monster.StartChase(target->GetPlayerID());
            break;
        }
        case MonsterState::Chase: {

            // 복귀 거리
            const float leash = data.ai.leashRange;

            // 일정 거리 이상 가면 초기화
            if (monster.DistSqFromSpawn() > leash * leash)
            {
                monster.StartReturn();
                break;
            }

            PlayerRef target;
            auto it = players_.find(monster.GetTargetID());
            // 타겟이 없거나 죽으면 새로운 타깃 찾기
            if (it != players_.end() && !it->second->IsDead() && !portalPending_.count(it->first))
                target = it->second;
            else
                target = FindNearestPlayer(monster, data.ai.aggroRange);

            if (!target)
            {
                monster.StartReturn();
                break;
            }

            // 공격 범위까지 접근
            moved = MoveMonsterToward(
                monster, target->GetX(), target->GetY(), target->GetZ(), step, data.ai.attackRange * 0.9f);

            // 공격 범위 안이면 쿨타임 체크하여 공격
            const float atk = data.ai.attackRange;
            const auto cooldown =
                std::chrono::milliseconds(Combat::AttackCooldownMs(data.ai.attackCooldownMs, monster.GetStat()));
            if (monster.DistSqTo(target->GetX(), target->GetY(), target->GetZ()) <= atk * atk &&
                monster.TryUseAttack(now, cooldown))
            {
                MonsterAttack(monster, target);
            }
            break;
        }
        case MonsterState::Return: {
            // 스폰 위치 확인
            moved =
                MoveMonsterToward(monster, monster.GetSpawnX(), monster.GetSpawnY(), monster.GetSpawnZ(), step, 0.f);

            const float eps = ZoneConst::MONSTER_ARRIVE_EPSILON;
            if (monster.DistSqFromSpawn() <= eps * eps)
            {
                monster.SetIdle();
                if (monster.ResetHp())
                    BroadcastMonsterHp(monster);
            }
            break;
        }
    }
    if (moved)
        BroadcastMonsterMove(monster);
}

PlayerRef Zone::FindNearestPlayer(const Monster& monster, float range) const
{
    PlayerRef nearest;

    float bestSq = range * range;

    playerGrid_.ForEachInRange(monster.GetX(), monster.GetZ(), range, [&](uint64_t playerID) {
        if (portalPending_.count(playerID))
            return;

        auto it = players_.find(playerID);
        if (it == players_.end())
            return;

        const PlayerRef& player = it->second;
        if (player->IsDead())
            return;

        // 플레이어 위치 체크
        float dsq = monster.DistSqTo(player->GetX(), player->GetY(), player->GetZ());
        // 이전 플레이어보다 가까우면 교체
        if (dsq <= bestSq)
        {
            bestSq = dsq;
            nearest = player;
        }
    });

    return nearest;
}

void Zone::BroadcastMonsterMove(const Monster& monster)
{
    RES_MonsterMovePacket pkt{};
    pkt.header.id = PKT_S_MONSTER_MOVE;
    pkt.header.size = sizeof(pkt);
    pkt.monsterUID = monster.GetMonsterUID();
    pkt.x = monster.GetX();
    pkt.y = monster.GetY();
    pkt.z = monster.GetZ();
    BroadcastNear(CellOf(monster), &pkt, sizeof(pkt));
}

void Zone::RespawnMonster(Monster& monster)
{
    monster.Respawn();

    const AoiCell cell = CellOf(monster);
    monsterGrid_.Add(monster.GetMonsterUID(), cell);

    RES_MonsterSpawnPacket pkt{};
    pkt.header.id = PKT_S_MONSTER_SPAWN;
    pkt.header.size = sizeof(pkt);
    pkt.count = 1;

    std::vector<MonsterInfo> one{ToInfo(monster)};
    if (SendBufferRef buf = SendBufferManager::MakeList(pkt, one))
        BroadcastNear(cell, buf->Buffer(), static_cast<uint16_t>(buf->AllocSize()));
}

bool Zone::MoveMonsterToward(Monster& monster, float tx, float ty, float tz, float step, float stopDist)
{
    const AoiCell from = CellOf(monster);
    if (!monster.MoveToward(tx, ty, tz, step, stopDist))
        return false;

    OnMonsterCellChanged(monster, from, CellOf(monster));
    return true;
}
