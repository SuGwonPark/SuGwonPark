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

// 파티: 데이터는 PartyMirror(party_)가 들고 있고, 여기서는 Gateway 전송과 동기화 요청 처리

uint64_t Zone::GetPartyID(uint64_t playerID) const
{
    return party_.GetPartyID(playerID);
}

bool Zone::IsSameParty(uint64_t a, uint64_t b) const
{
    return party_.IsSame(a, b);
}

void Zone::FlushPartyStats()
{
    party_.ForEach([&](uint64_t playerID, uint64_t /*partyID*/) {
        auto it = players_.find(playerID);
        if (it == players_.end() || portalPending_.count(playerID))
            return;

        const Player& p = *it->second;
        PartyMemberStat st{};
        st.playerID = playerID;
        st.level = p.GetLevel();
        st.hp = p.GetHp();
        st.maxHp = p.GetMaxHp();
        st.mp = p.GetMp();
        st.maxMp = p.GetMaxMp();

        // 이전에 보낸 스탯과 같으면 생략
        if (!party_.MarkIfChanged(st))
            return;

        GatewaySession::GetInstance()->SendInternal(
            PKT_INTERNAL_PARTY_MEMBER_STAT, zoneID_, channelID_, &st, sizeof(st));
    });
}

// 파티 동기화 (파티 변경, 재접속, 탈퇴 등)
void Zone::HandlePartySync(uint64_t playerID, uint64_t partyID)
{
    auto self = shared_from_this();
    Post([self, playerID, partyID]() { self->party_.Set(playerID, partyID); });
}
