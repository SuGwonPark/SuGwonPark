#pragma once
#include "World/Zone.h"
#include "Object/Player.h"
#include "Object/Monster.h"
#include "ServerCore/Protocol/Packets.h"

// Zone*.cpp 여러 파일에서 같이 쓰는 패킷 변환 도우미 (Zone.cpp에 static으로 있던 것)

inline PlayerInfo ToInfo(const Player& p)
{
    PlayerInfo info{};
    info.playerID = p.GetPlayerID();
    info.classType = p.GetClassType();
    info.gender = p.GetGender();
    info.level = p.GetLevel();
    strncpy_s(info.name, p.GetName().c_str(), _TRUNCATE);
    info.x = p.GetX();
    info.y = p.GetY();
    info.z = p.GetZ();
    info.maxhp = p.GetMaxHp();
    info.hp = p.GetHp();
    info.maxMp = p.GetMaxMp();
    info.mp = p.GetMp();
    info.weaponID = p.GetEquip(EquipSlotType::Weapon).itemID;
    info.armorID = p.GetEquip(EquipSlotType::Armor).itemID;
    return info;
}

inline MonsterInfo ToInfo(const Monster& m)
{
    MonsterInfo info{};
    info.monsterUID = m.GetMonsterUID();
    info.monsterID = m.GetMonsterID();
    info.hp = m.GetHp();
    info.maxHp = m.GetMaxHp();
    info.x = m.GetX();
    info.y = m.GetY();
    info.z = m.GetZ();
    return info;
}

inline DropInfo ToInfo(const DropItem& d, std::chrono::steady_clock::time_point now)
{
    DropInfo info{};
    info.dropUID = d.dropUID;
    info.itemID = d.itemID;
    info.count = d.count;
    info.x = d.x;
    info.y = d.y;
    info.z = d.z;
    info.ownerID = d.owner.playerID;
    info.ownerPartyID = d.owner.partyID;
    info.ownerRemainMs =
        now < d.ownerUntil
            ? static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(d.ownerUntil - now).count())
            : 0;

    return info;
}

inline RES_PlayerStatPacket MakeStatPacket(const Player& player)
{
    RES_PlayerStatPacket pkt{};
    pkt.header.id = PKT_S_PLAYER_STAT;
    pkt.header.size = sizeof(pkt);
    pkt.playerID = player.GetPlayerID();
    pkt.hp = player.GetHp();
    pkt.maxHp = player.GetMaxHp();
    pkt.mp = player.GetMp();
    pkt.maxMp = player.GetMaxMp();
    return pkt;
}

inline RES_MyStatPacket MakeMyStatPacket(const Player& player)
{
    RES_MyStatPacket pkt{};
    pkt.header.id = PKT_S_MY_STAT;
    pkt.header.size = sizeof(pkt);
    pkt.stat = ToStatInfo(player.GetStat());
    return pkt;
}
