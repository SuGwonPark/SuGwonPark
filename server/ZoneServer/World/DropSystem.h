#pragma once
#include <chrono>
#include <unordered_map>
#include <vector>

#include "World/AoiGrid.h"

// 바닥 아이템 우선권
struct DropOwner
{
    uint64_t playerID = 0; // 개인
    uint64_t partyID = 0;  // 파티

    static DropOwner Player(uint64_t id)
    {
        return {id, 0};
    }
    static DropOwner Party(uint64_t id)
    {
        return {0, id};
    }
};

struct DropItem
{
    uint64_t dropUID;
    uint32_t itemID;
    uint32_t count;
    float x, y, z;
    DropOwner owner;                                  // 우선권 (0 = 누구나)
    std::chrono::steady_clock::time_point ownerUntil; // 이 시각 전까지는 owner만 주울 수 있음
    std::chrono::steady_clock::time_point despawnAt;  // 이 시각에 사라짐
};

// 존 안의 바닥 아이템 목록 + 시야 격자.
// 데이터만 관리하고 패킷 전송은 하지 않는다 (전송은 Zone이 결과를 받아서 처리).
// Zone의 멤버라서 Zone 작업 큐 안에서만 호출됨 → 락 없음
class DropSystem
{
  public:
    using TimePoint = std::chrono::steady_clock::time_point;

    explicit DropSystem(float cellSize) : grid_(cellSize) {}

    // 새 드롭 등록 (UID 발급 + 격자 등록). 등록된 드롭을 돌려준다
    const DropItem& Add(
        uint32_t itemID, uint32_t count, float x, float y, float z, const DropOwner& owner, TimePoint now);

    // 삭제. 있었으면 그 드롭이 있던 칸을 outCell에 넣고 true
    bool Remove(uint64_t dropUID, AoiCell& outCell);

    // 없으면 nullptr
    const DropItem* Find(uint64_t dropUID) const;

    AoiCell CellOf(const DropItem& d) const
    {
        return grid_.ToCell(d.x, d.z);
    }

    // 소멸 시간이 지난 드롭 UID 수집
    void CollectExpired(TimePoint now, std::vector<uint64_t>& out) const;

    // 줍기 권한: 우선권 시간이 지났거나, 본인 / 같은 파티면 true
    static bool HasPickupRight(const DropItem& d, uint64_t playerID, uint64_t partyID, TimePoint now);

    // cells 안에 있는 드롭마다 fn(const DropItem&) 호출
    template <typename Fn>
    void ForEachInCells(const std::vector<AoiCell>& cells, Fn&& fn) const
    {
        for (const AoiCell& c : cells)
        {
            grid_.ForEachInCell(c, [&](uint64_t uid) {
                auto it = drops_.find(uid);
                if (it != drops_.end())
                    fn(it->second);
            });
        }
    }

    void Clear()
    {
        grid_.Clear();
        drops_.clear();
    }

    size_t Count() const
    {
        return drops_.size();
    }

  private:
    AoiGrid grid_;
    std::unordered_map<uint64_t, DropItem> drops_;
    uint64_t nextUID_ = 0;
};
