#include "pch.h"
#include "World/DropSystem.h"
#include "World/ZoneConstants.h"

const DropItem& DropSystem::Add(
    uint32_t itemID, uint32_t count, float x, float y, float z, const DropOwner& owner, TimePoint now)
{
    DropItem d{};
    d.dropUID = ++nextUID_;
    d.itemID = itemID;
    d.count = count;
    d.x = x;
    d.y = y;
    d.z = z;
    d.owner = owner;
    d.ownerUntil = now + std::chrono::seconds(ZoneConst::DROP_OWNER_SEC);
    d.despawnAt = now + std::chrono::seconds(ZoneConst::DROP_DESPAWN_SEC);

    grid_.Add(d.dropUID, CellOf(d));
    return drops_.emplace(d.dropUID, d).first->second;
}

bool DropSystem::Remove(uint64_t dropUID, AoiCell& outCell)
{
    auto it = drops_.find(dropUID);
    if (it == drops_.end())
        return false;

    outCell = CellOf(it->second);
    grid_.Remove(dropUID, outCell);
    drops_.erase(it);
    return true;
}

const DropItem* DropSystem::Find(uint64_t dropUID) const
{
    auto it = drops_.find(dropUID);
    return it != drops_.end() ? &it->second : nullptr;
}

void DropSystem::CollectExpired(TimePoint now, std::vector<uint64_t>& out) const
{
    for (const auto& [uid, d] : drops_)
    {
        if (now >= d.despawnAt)
            out.push_back(uid);
    }
}

bool DropSystem::HasPickupRight(const DropItem& d, uint64_t playerID, uint64_t partyID, TimePoint now)
{
    if (now >= d.ownerUntil)
        return true;

    if (d.owner.playerID != 0)
        return d.owner.playerID == playerID;
    if (d.owner.partyID != 0)
        return partyID == d.owner.partyID;

    return true;
}
