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

// 처치 보상: 기여도 분배, 경험치/골드, 파티 루팅 규칙

void Zone::GiveRewards(const PlayerRef& player, const std::vector<RewardResult>& rewards)
{
    uint64_t gainedExp = 0;
    uint64_t gainedGold = 0;
    std::vector<uint16_t> changedSlots;

    for (const auto& r : rewards)
    {
        if (r.delivery != RewardDeliveryType::Direct)
            continue;

        switch (r.type)
        {
            case RewardItemType::Exp:
                gainedExp += r.count;
                break;

            case RewardItemType::Asset:
                if (r.value == static_cast<uint32_t>(AssetType::Gold))
                    gainedGold += r.count;
                else
                    std::cerr << "[Reward] 아직 처리하지 않는 Asset " << r.value << std::endl;
                break;

            case RewardItemType::Item: {
                const uint32_t left = player->GetInventory().Add(r.value, r.count, changedSlots);
                if (left > 0)
                {
                    std::cerr << "[Reward] 인벤토리 가득 참 playerID " << player->GetPlayerID() << ", itemID "
                              << r.value << ", 못 받은 수량 " << left << std::endl;
                }
                break;
            }
            default:
                break;
        }
    }

    if (gainedExp > 0)
    {
        const uint64_t maxExp = LevelTemplate::Instance().MaxExp();
        const uint64_t curExp = player->GetExp();
        // 이미 최대치 이상이면 0, 아니면 남은 만큼만
        gainedExp = (curExp >= maxExp) ? 0 : std::min(gainedExp, maxExp - curExp);

        if (gainedExp > 0)
        {
            const bool leveledUp = player->AddExp(gainedExp);

            RES_ExpPacket pkt{};
            pkt.header.id = PKT_S_EXP;
            pkt.header.size = sizeof(pkt);
            pkt.gainedExp = gainedExp;
            pkt.totalExp = player->GetExp();
            SendTo(player, &pkt, sizeof(pkt));

            if (leveledUp)
            {
                RES_LevelUpPacket pkt{};
                pkt.header.id = PKT_S_LEVEL_UP;
                pkt.header.size = sizeof(pkt);
                pkt.playerID = player->GetPlayerID();
                pkt.level = player->GetLevel();
                pkt.maxHp = player->GetMaxHp();
                pkt.hp = player->GetHp();
                pkt.maxMp = player->GetMaxMp();
                pkt.mp = player->GetMp();
                BroadcastNear(CellOf(*player), &pkt, sizeof(pkt)); // 나 포함

                // 레벨업시 내 스텟도 변화
                RES_MyStatPacket st = MakeMyStatPacket(*player);
                SendTo(player, &st, sizeof(st));
            }
        }
    }

    if (gainedGold > 0)
    {
        const uint64_t addgold = player->AddGold(gainedGold);
        if (addgold > 0)
        {
            RES_GoldPacket pkt{};
            pkt.header.id = PKT_S_GOLD;
            pkt.header.size = sizeof(pkt);
            pkt.delta = static_cast<int64_t>(addgold);
            pkt.totalGold = player->GetGold();
            SendTo(player, &pkt, sizeof(pkt));
        }
    }

    // 아이템 지급
    CommitInventoryChange(player, changedSlots);
}

void Zone::DistributeRewards(const Monster& monster)
{
    if (monster.GetContributions().empty())
        return;

    std::vector<RewardResult> rolled;
    RewardTemplate::Instance().Roll(monster.GetData().rewardGroupID, rolled);

    uint64_t totalExp = 0, totalGold = 0;
    std::vector<RewardResult> drops;
    for (const RewardResult& r : rolled)
    {
        // 지급 방식
        switch (r.delivery)
        {
            case RewardDeliveryType::Drop: {
                drops.push_back(r);
            }
            break;
            case RewardDeliveryType::Direct: {
                // 보상 타입
                if (r.type == RewardItemType::Exp)
                    totalExp += r.count;
                else if (r.type == RewardItemType::Asset && r.value == static_cast<uint32_t>(AssetType::Gold))
                    totalGold += r.count;
            }
            break;
            default:
                continue;
        }
    }
    std::vector<RewardGroup> groups;
    BuildRewardGroups(monster, groups);

    if (totalExp > 0 || totalGold > 0)
        DistributeExpGold(groups, totalExp, totalGold);
    if (!drops.empty())
        DistributeDrops(monster, groups, drops);
}

void Zone::BuildRewardGroups(const Monster& monster, std::vector<RewardGroup>& out) const
{
    // 1) 파티 단위로 기여도 합산
    for (const Monster::Contribution& c : monster.GetContributions())
    {
        const uint64_t partyID = GetPartyID(c.playerID);
        // 데이터가 있는지 체크
        auto g = std::find_if(out.begin(), out.end(), [&](const RewardGroup& x) {
            return partyID != 0 ? x.partyID == partyID : (x.partyID == 0 && x.playerID == c.playerID);
        });

        // 없으면 신규 추가
        if (g == out.end())
        {
            RewardGroup group;
            group.partyID = partyID;
            group.playerID = c.playerID;
            group.damage = c.damage;
            out.push_back(std::move(group));
        }
        else
            g->damage += c.damage; // 있으면 데미지 추가
    }

    // 2) 데미지 높은 순으로 정렬
    std::stable_sort(
        out.begin(), out.end(), [](const RewardGroup& a, const RewardGroup& b) { return a.damage > b.damage; });

    // 3) 그룹 별 근처 획득 대상 (근처에 없는 파티원 제외)
    for (RewardGroup& g : out)
        CollectRewardRecipients(g.partyID, g.playerID, monster, g.recipients);
}

void Zone::DistributeExpGold(const std::vector<RewardGroup>& groups, uint64_t totalExp, uint64_t totalGold)
{
    // 분모 = 전체 기여 데미지 (근처 인원이 없는 그룹 몫은 사라짐)
    uint64_t totalDamage = 0;
    for (const RewardGroup& g : groups)
        totalDamage += static_cast<uint64_t>(g.damage);
    if (totalDamage == 0)
        return;

    for (const RewardGroup& g : groups)
    {
        if (g.recipients.empty())
            continue;

        // 그룹 몫 (기여도 비율)
        const uint64_t dmg = static_cast<uint64_t>(g.damage);
        const uint64_t groupExp = totalExp * dmg / totalDamage;
        const uint64_t groupGold = totalGold * dmg / totalDamage;

        // 그룹 안에서는 근처 인원수로 균등
        const float n = g.recipients.size();
        const float bonus = (1 + (n * ZoneConst::PARTY_BONUS_PER_MEMBER / 10000));

        const uint64_t expEach = groupExp / n * bonus;
        const uint64_t goldEach = groupGold / n * bonus;
        if (expEach == 0 && goldEach == 0)
            continue;

        for (const PlayerRef& p : g.recipients)
        {
            std::vector<RewardResult> mine;
            if (expEach > 0)
                mine.push_back({RewardDeliveryType::Direct, RewardItemType::Exp, 0, static_cast<uint32_t>(expEach)});
            if (goldEach > 0)
                mine.push_back(
                    {RewardDeliveryType::Direct, RewardItemType::Asset, static_cast<uint32_t>(AssetType::Gold),
                     static_cast<uint32_t>(goldEach)});
            GiveRewards(p, mine);
        }
    }
}

void Zone::DistributeDrops(
    const Monster& monster, const std::vector<RewardGroup>& groups, const std::vector<RewardResult>& drops)
{
    const auto now = std::chrono::steady_clock::now();

    for (const RewardGroup& g : groups)
    {
        if (g.recipients.empty())
            continue;

        for (const RewardResult& r : drops)
            SpawnLootDrop(monster, r, g.partyID, g.recipients, now);
        return;
    }
}

bool Zone::CanReceiveReward(const Player& player, const Monster& monster) const
{
    if (player.IsDead() || portalPending_.count(player.GetPlayerID()))
        return false;

    return Math::IsWithinRange3D(
        player.GetX(), player.GetY(), player.GetZ(), monster.GetX(), monster.GetY(), monster.GetZ(),
        ZoneConst::REWARD_RANGE);
}

void Zone::CollectRewardRecipients(
    uint64_t partyID, uint64_t playerID, const Monster& monster, std::vector<PlayerRef>& out) const
{
    // 파티가 없을 경우
    if (partyID == 0)
    {
        auto it = players_.find(playerID);
        if (it != players_.end() && CanReceiveReward(*it->second, monster))
            out.push_back(it->second);
        return;
    }

    // 파티 멤버 확인
    party_.ForEachMember(partyID, [&](uint64_t pid) {
        auto it = players_.find(pid);
        if (it != players_.end() && CanReceiveReward(*it->second, monster))
            out.push_back(it->second);
    });
}

void Zone::SpawnLootDrop(
    const Monster& monster,
    const RewardResult& r,
    uint64_t partyID,
    const std::vector<PlayerRef>& recipients,
    std::chrono::steady_clock::time_point now)
{
}

uint64_t Zone::NextRoundRobin(uint64_t partyID, const std::vector<PlayerRef>& recipients)
{
    return 0;
}

void Zone::RollLootDice(
    const Monster& monster,
    const RewardResult& r,
    const std::vector<PlayerRef>& recipients,
    std::chrono::steady_clock::time_point now)
{
}

PartyLootRule Zone::GetLootRule(uint64_t partyID) const
{
    return PartyLootRule();
}

void Zone::ReleasePartyLootIfEmpty(uint64_t partyID) {}
