#pragma once
#include <cstdint>
#include "VarEnum.h"

// 패킷 필드에서 공통으로 쓰는 타입 모음
//  - 패킷 번호: PacketID.h
//  - 요청/응답 패킷: Packets.h
//  - 패킷 안에 들어가는 값/데이터 묶음: 이 파일

// 클라이언트와 약속한 프로토콜 한계값. 바꾸면 클라이언트도 같이 바꿔야 한다
namespace Net
{
inline constexpr uint16_t MAX_CLIENT_PACKET_SIZE = 4096; // 클라이언트 패킷 최대 크기
}

// 클라이언트와 공유하는 게임 규칙값
namespace Game
{
inline constexpr int MAX_CHARACTER_SLOT = 6;    // 계정당 캐릭터 슬롯 수
inline constexpr uint16_t INVENTORY_SIZE = 100; // 인벤토리 칸 수
inline constexpr uint64_t MAX_GOLD = 9'999'999'999;

inline constexpr uint8_t MAX_ITEM_OPTIONS = 6; // 장비 1개 옵션 최대 수 (기본 + 추가)

inline constexpr uint8_t EQUIP_SLOT_COUNT = 8; // EquipSlotType 1~7

inline constexpr uint8_t MAX_PARTY_SIZE = 6;   // 파티 최대 인원
} // namespace Game

// 아래 구조체는 패킷 바이트에 그대로 복사되므로 반드시 1바이트 정렬
#pragma pack(push, 1)

struct CharacterSummary
{ // 캐릭터 목록 한 줄
    uint64_t playerID;
    uint32_t charID;
    uint64_t exp;
    char name[50];
};

struct PlayerInfo
{ // 다른 유저에게 보여줄 최소 정보
    uint64_t playerID;
    ClassType classType;
    GenderType gender;
    uint16_t level;
    char name[50];
    float x, y, z;
    int32_t maxhp;
    int32_t hp;
    int32_t maxMp;
    int32_t mp;
    uint32_t weaponID; // 외형: 착용 무기 itemID (0 = 없음)
    uint32_t armorID;  // 외형: 착용 몸통 itemID
};

struct MonsterInfo
{
    uint64_t monsterUID;
    uint32_t monsterID;
    float x, y, z;
    int32_t hp;
    int32_t maxHp;
};

struct SkillHit
{ // 스킬에 맞은 대상 1건
    ObjectType targetType;
    uint64_t targetUID;
    int32_t damage;
    int32_t targetHp; // 맞은 뒤 남은 HP
};

struct DropInfo
{
    uint64_t dropUID;
    uint32_t itemID;
    uint32_t count;
    float x, y, z;
    uint64_t ownerID;       // 우선권 가진 플레이어 (0 = 누구나)
    uint64_t ownerPartyID;  // 우선권 파티 - 자유 획득 (0 = 없음)
    uint32_t ownerRemainMs; // 우선권 남은 시간 (0이면 누구나)
};

struct ItemOptionInfo
{
    StatType statType;
    ValueType valueType;
    int32_t value;
};

struct InventorySlotInfo
{
    uint16_t slot;
    uint64_t itemUID;
    uint32_t itemID;
    uint32_t count;
    uint8_t optionCount;                            // 장비만 1 이상
    ItemOptionInfo options[Game::MAX_ITEM_OPTIONS]; // 앞에서 optionCount개만 유효
};

struct EquipSlotInfo
{                            // 장착 칸 1개 (S_EQUIPMENT 전용)
    EquipSlotType equipSlot; // 1~7
    uint64_t itemUID;        // 0 = 빈 칸
    uint32_t itemID;         // 0 = 빈 칸
    uint8_t optionCount;
    ItemOptionInfo options[Game::MAX_ITEM_OPTIONS];
};

// 최종 스탯 (기본 + 장비 + 버프)
struct StatInfo
{
    int32_t maxHp;
    int32_t maxMp;
    int32_t damage;
    int32_t defense;
    int32_t critRate;    // 만분율 (500 = 5%)
    int32_t critDamage;  // 만분율 (15000 = 150%)
    int32_t attackSpeed; // 공격속도 증가 만분율 (15000 = 150%)
    float moveSpeed;
    int32_t hpRegen; // 1초당
    int32_t mpRegen;
};

struct PartyMemberStat
{ // 파티원 상태 (Zone → Gateway → 파티원)
    uint64_t playerID;
    uint16_t level;
    int32_t hp;
    int32_t maxHp;
    int32_t mp;
    int32_t maxMp;
};

struct PartyMemberInfo
{ // 파티원 1명 (S_PARTY_INFO)
    uint64_t playerID;
    uint32_t charID; // 캐릭터 종류 (직업 아이콘용)
    uint32_t zoneID; // 현재 존
    uint32_t channelID;
    char name[50];
    uint16_t level; // 아래는 Zone이 한 번이라도 보낸 뒤부터 유효 (그전엔 0)
    int32_t hp;
    int32_t maxHp;
    int32_t mp;
    int32_t maxMp;
};

// 주사위 결과 1명
struct LootDiceEntry
{
    uint64_t playerID;
    uint8_t roll; // 1 ~ 100
};

#pragma pack(pop)
