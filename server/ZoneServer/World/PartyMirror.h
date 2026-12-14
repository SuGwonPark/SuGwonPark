#pragma once
#include <cstring>
#include <unordered_map>
#include <algorithm>
#include <cstdint>
#include <vector>

#include "ServerCore/Protocol/ProtocolTypes.h"

// Gateway PartyManager(원본)의 존 쪽 사본.
// 이 존에 있는 플레이어의 파티 번호와, 파티원 스탯을 마지막으로 보낸 값을 들고 있다.
// 데이터만 관리하고 전송은 Zone이 한다. Zone 작업 큐 안에서만 호출됨 → 락 없음
class PartyMirror
{
  public:
    // 파티 없으면 0
    uint64_t GetPartyID(uint64_t playerID) const
    {
        auto it = partyOf_.find(playerID);
        return it != partyOf_.end() ? it->second : 0;
    }

    // 본인이거나 같은 파티면 true
    bool IsSame(uint64_t a, uint64_t b) const
    {
        if (a == b)
            return true;
        const uint64_t pa = GetPartyID(a);
        return pa != 0 && pa == GetPartyID(b);
    }

    // Gateway 동기화 (partyID 0 = 파티 없음). 다음 Flush 때 스탯을 다시 보내도록 기록도 지운다
    void Set(uint64_t playerID, uint64_t partyID)
    {
        statSent_.erase(playerID);

        const uint64_t oldPartyID = GetPartyID(playerID);

        if (partyID == 0)
            partyOf_.erase(playerID);
        else
            partyOf_[playerID] = partyID;

        if (oldPartyID != 0 && oldPartyID != partyID)
            ReleaseLootIfEmpty(oldPartyID);
    }

    // 존에서 나갈 때
    void Remove(uint64_t playerID)
    {
        uint64_t oldPartyID = GetPartyID(playerID);

        partyOf_.erase(playerID);
        statSent_.erase(playerID);

        if (oldPartyID != 0)
            ReleaseLootIfEmpty(playerID);
    }

    // Gateway 끊김 등으로 전부 비울 때
    void Clear()
    {
        partyOf_.clear();
        statSent_.clear();
        loot_.clear();
    }

    // 파티가 있는 플레이어마다 fn(playerID, partyID)
    template <typename Fn>
    void ForEach(Fn&& fn) const
    {
        for (const auto& [playerID, partyID] : partyOf_)
            fn(playerID, partyID);
    }

    // 같은 파티원마다 fn(playerID)
    template <typename Fn>
    void ForEachMember(uint64_t partyID, Fn&& fn) const
    {
        if (partyID == 0)
            return;
        for (const auto& [playerID, pid] : partyOf_)
        {
            if (pid == partyID)
                fn(playerID);
        }
    }

    // 지난번 보낸 값과 다르면 기록하고 true (보내야 함), 같으면 false
    bool MarkIfChanged(const PartyMemberStat& st)
    {
        auto it = statSent_.find(st.playerID);
        // 바이트 정렬 구조체라 memcmp로 비교 가능
        if (it != statSent_.end() && std::memcmp(&it->second, &st, sizeof(st)) == 0)
            return false;
        statSent_[st.playerID] = st;
        return true;
    }

    PartyLootRule GetLootRule(uint64_t partyID)
    {
        auto it = loot_.find(partyID);
        return it != loot_.end() ? it->second.rule : PartyLootRule::RoundRobin;
    }

    void SetLootRule(uint64_t partyID, PartyLootRule rule)
    {
        if (partyID != 0)
            loot_[partyID].rule = rule;
    }

    // 순차 획득 : memberList
    uint64_t NextRoundRobin(uint64_t partyID, const std::vector<uint64_t>& memberList)
    {
        if (memberList.empty())
            return 0;

        uint64_t& lastID = loot_[partyID].lastRoundRobinID;
        uint64_t nextID = 0;
        uint64_t firstID = 0;

        bool isTrue = false;
        for (uint64_t id : memberList)
        {
            // 분배 확정 및 종료
            if (lastID == 0 || isTrue)
            {
                nextID = id;
                break;
            }

            // 임시 저장 (한바퀴 다돌았거나 기존 유저 탈퇴시 처음부터 돌기위해)
            if (firstID == 0)
                firstID = id;

            // 다음 멤버 차례
            if (lastID == id)
                isTrue = true;
        }

        return nextID > 0 ? nextID : firstID;
    }

  private:
    // 해당 존에 파티가 없으면 루팅 상태 해제
    void ReleaseLootIfEmpty(uint64_t partyID)
    {
        for (const auto& [playerID, pid] : partyOf_)
        {
            if (pid == partyID)
                return;

            loot_.erase(partyID);
        }
    }

    struct LootState
    {
        PartyLootRule rule = PartyLootRule::RoundRobin;
        uint64_t lastRoundRobinID = 0; // 순차 획득 마지막 받은 유저ID
    };

  private:
    std::unordered_map<uint64_t, uint64_t> partyOf_;         // playerID → partyID
    std::unordered_map<uint64_t, PartyMemberStat> statSent_; // playerID → 마지막으로 보낸 스탯
    std::unordered_map<uint64_t, LootState> loot_;           //  partyID, LootState
};
