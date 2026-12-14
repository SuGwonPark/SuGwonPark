#pragma once
#include "iostream"

namespace ZoneConst
{
inline constexpr float MAX_MOVE_SPEED = 10.f;
inline constexpr float MIN_MOVE_SPEED = 1.f;

inline constexpr int ZONE_TICK_MS = 100;              // 존 업데이트 주기 (10Hz)
inline constexpr float MONSTER_ARRIVE_EPSILON = 0.1f; // 이 거리 안이면 도착으로 봄
inline constexpr float MAX_TICK_DT = 0.5f;

inline constexpr float ATTACK_RANGE_TOLERANCE = 1.0f; // 지연으로 인한 위치 오차 허용

inline constexpr float PLAYER_REGEN_INTERVAL_SEC = 1.0f; // 자동 회복 시 간격
inline constexpr float AOI_CELL_SIZE = 20.f;             // AOI 셀 크기 (20m)

inline constexpr float CAST_MOVE_EPSILON = 0.1f;         // 시전 시작 위치에서 이 이상 움직이면 시전 취소

inline constexpr float PARTY_STAT_INTERVAL_SEC = 0.5f; // 파티원 스탯 전송 주기 (바뀐 것만)

// 보상
inline constexpr float REWARD_RANGE = 50.f;                  // 몬스터 기준 이 거리 안에 있어야 보상 (파티원 포함)
inline constexpr uint32_t PARTY_BONUS_PER_MEMBER = 1000; // 파티원 1명 추가당 경험치 +10% (만분율)

// 아이템 드랍
inline constexpr int DROP_OWNER_SEC = 30;    // 기여도 1등이 주울 수 있는 시간
inline constexpr int DROP_DESPAWN_SEC = 120; // 바닥 아이템이 사라지는 시간
inline constexpr float PICKUP_RANGE = 3.f;   // 줍기 거리
inline constexpr float DROP_SCATTER = 1.5f;  // 드랍 위치 흩뿌림 반경
// 아이템 드랍 End

// 자동 저장 플레이어 1/AutoSave_SLICES 만큼 나눠서 저장.
inline constexpr float AUTOSAVE_TICK_SEC = 10.f;
inline constexpr uint32_t AUTOSAVE_SLICES = 6;

inline constexpr int DOT_TICK_MS = 1000; // DOT 데미지 처리 주기 (1초)

inline constexpr uint16_t EQUIP_SLOT_BASE = 10000;   // DB item.slot: 0~99 인벤토리, 10000+EquipSlot 장착

//////////////// 임시 데이터들 나중에 템플릿으로 뺴던가 해야함
inline constexpr int32_t PLAYER_HP_REGEN = 1; // 회복 1회당 (임시)
inline constexpr int32_t PLAYER_MP_REGEN = 2; // 임시

inline constexpr float PLAYER_ATTACK_RANGE = 2.5f;    // 캐릭터 공격 범위		(임시)
inline constexpr float PLAYER_ATTACK_ANGLE = 120.f;   // 논타겟 기본 공격 부채꼴 각도 (임시)

inline constexpr int PLAYER_ATTACK_COOLDOWN_MS = 500; // (임시)

inline constexpr float TICK_STAT_INTERVAL_SEC = 5.f; // 틱 측정 출력 주기 (부하 테스트용)

inline constexpr uint8_t ZONE_SERVER_ID = 1; // 존 서버 프로세스 번호 (itemUID용). 여러 대 띄우면 Config로 옮겨야 함


} // namespace ZoneConst
