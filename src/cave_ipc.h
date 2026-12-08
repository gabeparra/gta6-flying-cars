#ifndef CAVE_IPC_H
#define CAVE_IPC_H

#include <stdint.h>

// Shared binary ABI between gta6-flying-cars.elf (external daemon)
// and the execute-only (XO-safe) position-independent cave inside GTA VI eboot.bin.

#define FLIGHT_CAVE_VERSION      UINT32_C(3)
#define FLIGHT_SHARED_MAGIC      UINT32_C(0x464C5936) // "FLY6"
#define FLIGHT_SHARED_SENTINEL   UINT64_C(0x52495041464C5936) // patched with shared_addr

// Command flags executed on GTA VI's main thread inside PadReadStateHook.
#define CAVE_APPLY_XFORM    UINT32_C(1u << 0)
#define CAVE_APPLY_VEL      UINT32_C(1u << 1)
#define CAVE_APPLY_REPAIR   UINT32_C(1u << 2)
#define CAVE_APPLY_NPCS     UINT32_C(1u << 3)

// Reserved high bit in pad_block_mask: neutralize left stick (lx/ly -> 128) for GTA VI
// while actively flying so GTA's native mid-air car flip/roll torque does not fight steering.
#define FLIGHT_PAD_MASK_LSTICK UINT32_C(0x80000000)

enum {
    FLIGHT_VMA_CACHE_SIZE = 8,
    FLIGHT_MAX_NPC_CMDS = 8
};

typedef struct {
    uint64_t start[FLIGHT_VMA_CACHE_SIZE];
    uint64_t end[FLIGHT_VMA_CACHE_SIZE];
    uint32_t count;
    uint32_t next;
} FlightVmaCache;

typedef struct {
    uint32_t buttons;
    uint8_t lx, ly;
    uint8_t rx, ry;
    uint8_t l2, r2;
    uint8_t connected;
    uint8_t pad_align;
} CavePadSample;

typedef struct {
    uint64_t ptr;
    uint32_t handle;
    uint32_t _pad;
    float vx, vy, vz;
    float _pad2;
} CaveNpcVelCmd;

typedef struct {
    uint32_t flags;
    uint32_t veh_handle;
    uint64_t veh_ptr;
    float xform[12];                    // right(4), forward(4), up(4)
    float z_nudge;
    float vel[3];
    uint32_t npc_count;
    uint32_t _pad;
    CaveNpcVelCmd npcs[FLIGHT_MAX_NPC_CMDS];
} CaveCmdBlock;

// Lives in a verified-zero RW block inside eboot.bin (always CPU-readable/writable,
// so the execute-only .text cave NEVER reads from .text or .rodata!).
typedef struct {
    uint32_t magic;
    uint32_t version;
    volatile uint32_t ready;            // 0 = pure passthrough, 1 = active
    uint32_t cave_size;
    uint64_t cave_addr;
    uint64_t eboot_base;
    uint64_t orig_pad_read_state;
    uint64_t fn_get_process_time;       // 0 = fallback to FrameTimeUs

    // Float constants stored in RW memory so the XO code cave has zero .rodata reads.
    float c_32;                         // 32.0f
    float c_inv32;                      // 0.03125f
    float c_9;                          // 9.0f
    float c_zero;                       // 0.0f

    // --- Daemon -> Cave controls ---
    volatile uint32_t pad_block_mask;   // buttons masked from GTA VI while chord is held
    volatile uint32_t cmd_seq;          // incremented by daemon after writing cmd
    volatile uint32_t applied_seq;      // written by cave after executing cmd
    uint32_t _hdr_pad;
    CaveCmdBlock cmd;

    // --- Cave -> Daemon per-frame snapshot ---
    volatile uint32_t frame_seq;
    volatile uint32_t in_gameplay;
    volatile uint32_t veh_valid;
    volatile uint32_t veh_handle;
    uint64_t veh_ptr;
    uint64_t hook_calls;
    uint64_t now_us;
    float veh_xform[12];                // right(4), forward(4), up(4)
    float veh_pos[3];
    uint32_t _snap_pad;
    CavePadSample pad;

    // --- Cave internal state (zero .bss in cave) ---
    volatile uint32_t in_tick;
    int32_t primary_pad_handle;
    uint64_t last_tick_us;
    FlightVmaCache vma;
} FlightShared;

_Static_assert(sizeof(FlightShared) <= 0x1000, "FlightShared must fit in 4 KiB");

#endif
