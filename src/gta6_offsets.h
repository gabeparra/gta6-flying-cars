#ifndef GTA6_OFFSETS_H
#define GTA6_OFFSETS_H

#include <stdint.h>

// Verified RVAs for Grand Theft Auto VI (PS5 Title ID: PPSA38500, Version: 01.002.001).
// All values are relative to the eboot.bin image base (typically 0x400000).
//
// Attribution: PPSA38500 01.002.001 engine/GOT offsets cross-referenced from
// open-source PS5 GTA VI research:
//   - ZiZc3/VI-Patch (https://github.com/ZiZc3/VI-Patch)
//   - voidgrain/vice-suite (https://github.com/voidgrain/vice-suite, CC BY-NC-SA 4.0)
//   - XeMo/basic-menu-src (https://github.com/insertwhatever/basic-menu-src)
//   - Kuroosh/vice-mod-menu-ps5 (https://github.com/Kuroosh/vice-mod-menu-ps5)

#define GTA6_TITLE_ID                    "PPSA38500"
#define GTA6_VERSION_STR                 "01.002.001"
#define GTA6_IMAGE_SIZE                  UINT64_C(0x0E7C8000)

// GOT import slots inside eboot.bin (firmware-independent for 01.002.001)
#define GTA6_GOT_SCE_PAD_READ_STATE      UINT64_C(0x0A3EA780)
#define GTA6_GOT_SCE_KERNEL_VQUERY       UINT64_C(0x0A3EA9C0)

// Version fingerprint: CheatTable function pointers
#define GTA6_RVA_CHEAT_TABLE             UINT64_C(0x09ECE1D0)
#define GTA6_RVA_CHEAT_HEAL_REPAIR       UINT64_C(0x053775C0)
#define GTA6_RVA_CHEAT_WANTED_UP         UINT64_C(0x05377AC0)
#define GTA6_RVA_CHEAT_WANTED_DOWN       UINT64_C(0x05377D50)
#define GTA6_RVA_CHEAT_WEATHER           UINT64_C(0x053780C0)

// Core game state & entity globals
#define GTA6_RVA_GAME_STATE_FLAGS        UINT64_C(0x0AD94BA0) // u32 == 0x30003 in free roam
#define GTA6_GAME_STATE_FREE_ROAM        UINT32_C(0x00030003)
#define GTA6_RVA_LOCAL_PLAYER_PED        UINT64_C(0x0DCDBCB0) // CPed*
#define GTA6_RVA_LOCAL_PLAYER_VEH        UINT64_C(0x0DCEBCE0) // CVehicle*
#define GTA6_RVA_FRAME_TIME_US           UINT64_C(0x0E3BE220) // u32 frame time in microseconds
#define GTA6_RVA_PHYSICS_LOCK_SINGLETON  UINT64_C(0x0E6B6F10)
#define GTA6_RVA_ENTITY_POOLS            UINT64_C(0x0E799500)
#define GTA6_RVA_VEHICLE_POOL_PTR        UINT64_C(0x0E799510) // EntityPools[2] (CVehicle pool)

// Verified CVehicle subclass vtable RVAs (PPSA38500 v01.002.001)
#define GTA6_VTBL_VEH_AUTOMOBILE         UINT64_C(0x0A38D858)
#define GTA6_VTBL_VEH_BOAT               UINT64_C(0x0A38E198)
#define GTA6_VTBL_VEH_HELI               UINT64_C(0x0A38E638)
#define GTA6_VTBL_VEH_PLANE              UINT64_C(0x0A38EAF8)

// Engine physics & vehicle functions
#define GTA6_RVA_PHYSICS_UNLOCK          UINT64_C(0x00001000) // void(void* singleton)
#define GTA6_RVA_PHYSICS_LOCK            UINT64_C(0x00001050) // void(void* singleton)
#define GTA6_RVA_GET_VEH_PARTS_COMP      UINT64_C(0x0028BDB0) // uint8_t*(uint32_t vehHandle)
#define GTA6_RVA_GET_PHYSICS_COLLIDER    UINT64_C(0x00497140) // uint8_t*(uint32_t entityHandle)
#define GTA6_RVA_SYNC_ENT_LOOKUP         UINT64_C(0x00DFB600) // uint8_t*(uint32_t entityHandle)
#define GTA6_RVA_SET_COLLIDER_VELOCITY   UINT64_C(0x01E7C8A0) // void(uint8_t* sub, __m128 vel)
#define GTA6_RVA_SYNC_ENT_APPLY          UINT64_C(0x03761070) // void(uint8_t* syncObj)

// Entity & collider structure offsets
#define GTA6_ENT_TYPE_OFF                0x30u  // uint8_t: 2 == vehicle
#define GTA6_ENT_XFORM_OFF               0x40u  // 64 bytes: right(16), fwd(16), up(16), sectorPos(16)
#define GTA6_ENT_HANDLE_OFF              0x9Cu  // uint32_t handle
#define GTA6_ENT_VTBL_SET_XFORM          0x178u // void(ent*, const void* xform, int, int, int)
#define GTA6_COLLIDER_VTBL_SET_VEL       0x150u // void(phys*, __m128 vel)
#define GTA6_HANDLE_TYPE_VEHICLE         2u

// Entity pool structure offsets
#define GTA6_POOL_BASE_OFF               0x00u  // uint8_t*
#define GTA6_POOL_STRIDE_OFF             0x08u  // uint32_t
#define GTA6_POOL_CAP_OFF                0x0Cu  // uint32_t
#define GTA6_POOL_FLAGS_OFF              0x20u  // uint32_t*
#define GTA6_POOL_ACTIVE_MASK_OFF        0x28u  // uint32_t

// Code cave scan range inside eboot.bin .text padding.
// VI-Patch uses caves in 0x8F692E0..0x8F6A5FF and 0x8F6AE00..0x8F6BFF8.
// Scanning the verified-zero tail finds clean space without ever colliding with VI-Patch.
#define GTA6_CAVE_SCAN_START             UINT64_C(0x08F6A000)
#define GTA6_CAVE_SCAN_END               UINT64_C(0x08F6C000)
#define GTA6_CAVE_PREF_GAP_START         UINT64_C(0x08F6A600)
#define GTA6_CAVE_PREF_GAP_END           UINT64_C(0x08F6AE00)

#endif
