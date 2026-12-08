// Execute-Only (XO-safe) position-independent code cave for GTA VI (PPSA38500 v01.002.001).
// PS5 .text pages are hardware Execute-Only: reading data from .text/.rodata causes XO_VIOLATION.
// Therefore ALL config, function pointers, and float constants live in FlightShared (RW memory),
// loaded via a single patched 64-bit immediate (FLIGHT_SHARED_SENTINEL).
// scripts/bin2header.py enforces ZERO (%rip) data reads and ZERO .rodata bytes at build time.

#include "cave_ipc.h"
#include "gta6_offsets.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <xmmintrin.h>

#define SCE_KERNEL_PROT_CPU_READ  0x1u
#define SCE_KERNEL_PROT_CPU_WRITE 0x2u

typedef struct {
    void *start;
    void *end;
    uint64_t offset;
    int32_t protection;
    int32_t memoryType;
    uint8_t flags;
    char name[32];
    uint8_t pad[7];
} Ps5VirtualQueryInfo;

_Static_assert(sizeof(Ps5VirtualQueryInfo) == 0x48, "Ps5VirtualQueryInfo size");

typedef struct {
    uint32_t buttons;
    uint8_t lx, ly;
    uint8_t rx, ry;
    uint8_t l2, r2;
    uint8_t pad0[0x42];
    uint8_t connected;
    uint8_t pad1[0x13];
} Ps5PadData;

_Static_assert(__builtin_offsetof(Ps5PadData, connected) == 0x4C, "Ps5PadData.connected offset");

typedef int32_t  (*PadReadStateFn)(int32_t handle, Ps5PadData *data);
typedef int32_t  (*VirtualQueryFn)(const void *addr, int flags, Ps5VirtualQueryInfo *info, size_t size);
typedef uint64_t (*GetProcessTimeFn)(void);
typedef void     (*LockFn)(void *singleton);
typedef uint8_t *(*GetPhysFn)(uint32_t handle);
typedef uint8_t *(*GetCompFn)(uint32_t handle);
typedef void     (*SetSubVelFn)(uint8_t *sub, __m128 vel);
typedef void     (*ColliderSetVelFn)(uint8_t *phys, __m128 vel);
typedef void     (*SetXformFn)(uint8_t *ent, const void *xform, int a, int b, int c);
typedef void     (*SyncApplyFn)(uint8_t *sync_obj);

static inline FlightShared *get_shared_ptr(void)
{
    uint64_t addr;
    // Patched by ps5_injector before writing the cave into GTA VI.
    __asm__("movabsq $0x52495041464c5936, %0" : "=r"(addr));
    return (FlightShared *)addr;
}

static inline uint32_t handle_of(const uint8_t *ent)
{
    return *(const uint32_t *)(ent + GTA6_ENT_HANDLE_OFF);
}

static __attribute__((noinline))
bool vma_ok(uint64_t base, FlightVmaCache *vc, uint64_t addr, uint64_t len, uint32_t prot)
{
    if (addr < UINT64_C(0x100000) || addr + len < addr)
        return false;
    if (prot == SCE_KERNEL_PROT_CPU_READ) {
        for (uint32_t i = 0; i < vc->count && i < FLIGHT_VMA_CACHE_SIZE; ++i) {
            if (addr >= vc->start[i] && addr + len <= vc->end[i])
                return true;
        }
    }
    VirtualQueryFn vq = *(VirtualQueryFn const *)(base + GTA6_GOT_SCE_KERNEL_VQUERY);
    if (!vq)
        return false;
    Ps5VirtualQueryInfo info;
    if (vq((const void *)addr, 0, &info, sizeof(info)) < 0)
        return false;
    uint64_t st = (uint64_t)info.start;
    uint64_t en = (uint64_t)info.end;
    if (((uint32_t)info.protection & prot) != prot || st > addr || en < addr + len)
        return false;
    if (prot == SCE_KERNEL_PROT_CPU_READ) {
        uint32_t idx = (vc->count < FLIGHT_VMA_CACHE_SIZE)
                           ? vc->count++
                           : (vc->next++ & (FLIGHT_VMA_CACHE_SIZE - 1u));
        vc->start[idx] = st;
        vc->end[idx] = en;
    }
    return true;
}

static __attribute__((noinline))
void read_pos(const FlightShared *s, const uint8_t *ent, float out[3])
{
    float c32 = *(const volatile float *)&s->c_32;
    int16_t sx = *(const int16_t *)(ent + 0x7Cu);
    int16_t sy = *(const int16_t *)(ent + 0x7Eu);
    out[0] = (float)sx * c32 + *(const float *)(ent + 0x70u);
    out[1] = (float)sy * c32 + *(const float *)(ent + 0x74u);
    out[2] = *(const float *)(ent + 0x78u);
}

static __attribute__((noinline))
void set_vel(FlightShared *s, uint8_t *ent, float vx, float vy, float vz)
{
    uint64_t base = s->eboot_base;
    uint32_t h = handle_of(ent);
    if (!h)
        return;
    void *lock = (void *)(base + GTA6_RVA_PHYSICS_LOCK_SINGLETON);
    ((LockFn)(base + GTA6_RVA_PHYSICS_LOCK))(lock);
    uint8_t *phys = ((GetPhysFn)(base + GTA6_RVA_GET_PHYSICS_COLLIDER))(h);
    if (phys && vma_ok(base, &s->vma, (uint64_t)phys, 0x10u, SCE_KERNEL_PROT_CPU_READ)) {
        float cz = *(const volatile float *)&s->c_zero;
        __m128 vel = _mm_set_ps(cz, vz, vy, vx);
        uint64_t sub_ptr = *(uint64_t *)(phys + 0x8u) & ~UINT64_C(0xF);
        if (sub_ptr && vma_ok(base, &s->vma, sub_ptr, 0x40u, SCE_KERNEL_PROT_CPU_READ)) {
            uint8_t *sub = *(uint8_t **)(sub_ptr + 0x38u);
            if (sub && vma_ok(base, &s->vma, (uint64_t)sub, 0x18u, SCE_KERNEL_PROT_CPU_READ) &&
                *(int32_t *)(sub + 0x10u) != 0)
                ((SetSubVelFn)(base + GTA6_RVA_SET_COLLIDER_VELOCITY))(sub, vel);
        }
        void **vtbl = *(void ***)phys;
        if (vtbl && vma_ok(base, &s->vma, (uint64_t)vtbl + GTA6_COLLIDER_VTBL_SET_VEL, 8u, SCE_KERNEL_PROT_CPU_READ)) {
            ColliderSetVelFn fn = (ColliderSetVelFn)vtbl[GTA6_COLLIDER_VTBL_SET_VEL / 8u];
            if (fn)
                fn(phys, vel);
        }
    }
    ((LockFn)(base + GTA6_RVA_PHYSICS_UNLOCK))(lock);
}

static __attribute__((noinline))
void set_xform(FlightShared *s, uint8_t *ent, const float m[12], float wx, float wy, float wz)
{
    uint64_t base = s->eboot_base;
    float c32 = *(const volatile float *)&s->c_32;
    float cinv32 = *(const volatile float *)&s->c_inv32;
    float cz = *(const volatile float *)&s->c_zero;

    uint8_t xform[0x40];
    const uint32_t *src = (const uint32_t *)(ent + GTA6_ENT_XFORM_OFF);
    uint32_t *dst = (uint32_t *)xform;
    for (uint32_t i = 0; i < 16u; ++i)
        dst[i] = src[i];
    float *xf = (float *)xform;
    for (uint32_t i = 0; i < 12u; ++i)
        xf[i] = m[i];

    int32_t nsx = (int32_t)(wx * cinv32);
    int32_t nsy = (int32_t)(wy * cinv32);
    if (wx < cz && (float)nsx * c32 > wx) nsx--;
    if (wy < cz && (float)nsy * c32 > wy) nsy--;
    *(float *)(xform + 0x30u) = wx - (float)nsx * c32;
    *(float *)(xform + 0x34u) = wy - (float)nsy * c32;
    *(float *)(xform + 0x38u) = wz;
    *(int16_t *)(xform + 0x3Cu) = (int16_t)nsx;
    *(int16_t *)(xform + 0x3Eu) = (int16_t)nsy;

    void *lock = (void *)(base + GTA6_RVA_PHYSICS_LOCK_SINGLETON);
    ((LockFn)(base + GTA6_RVA_PHYSICS_LOCK))(lock);
    void **vtbl = *(void ***)ent;
    if (vtbl && vma_ok(base, &s->vma, (uint64_t)vtbl + GTA6_ENT_VTBL_SET_XFORM, 8u, SCE_KERNEL_PROT_CPU_READ)) {
        SetXformFn fn = (SetXformFn)vtbl[GTA6_ENT_VTBL_SET_XFORM / 8u];
        if (fn)
            fn(ent, xform, 1, 1, 0);
    }
    if (*(const uint8_t *)(ent + GTA6_ENT_TYPE_OFF) == GTA6_HANDLE_TYPE_VEHICLE) {
        uint8_t *sync_obj = ((GetCompFn)(base + GTA6_RVA_SYNC_ENT_LOOKUP))(handle_of(ent));
        if (sync_obj)
            ((SyncApplyFn)(base + GTA6_RVA_SYNC_ENT_APPLY))(sync_obj);
    }
    ((LockFn)(base + GTA6_RVA_PHYSICS_UNLOCK))(lock);
}

static __attribute__((noinline))
void repair_parts(FlightShared *s, uint32_t vh)
{
    uint64_t base = s->eboot_base;
    float cz = *(const volatile float *)&s->c_zero;
    uint8_t *comp = ((GetCompFn)(base + GTA6_RVA_GET_VEH_PARTS_COMP))(vh);
    if (!comp || !vma_ok(base, &s->vma, (uint64_t)comp, 0xD0u, SCE_KERNEL_PROT_CPU_READ))
        return;
    uint32_t count = *(const uint32_t *)(comp + 0xC4u);
    uint8_t *arr = *(uint8_t **)(comp + 0xC8u);
    if (!arr || count == 0u || count > 256u)
        return;
    if (!vma_ok(base, &s->vma, (uint64_t)arr, (uint64_t)count * 20u,
                SCE_KERNEL_PROT_CPU_READ | SCE_KERNEL_PROT_CPU_WRITE))
        return;
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t *p = arr + (uint64_t)i * 20u;
        float max_hp = *(const float *)(p + 0x00u);
        if (max_hp < cz) max_hp = cz;
        if (max_hp > *(const float *)(p + 0x04u))
            *(uint8_t *)(p + 0x11u) = 1u;
        *(float *)(p + 0x04u) = max_hp;
    }
}

static __attribute__((noinline))
bool valid_player_veh(FlightShared *s, uint8_t **out_veh, float out_pos[3])
{
    uint64_t base = s->eboot_base;
    uint8_t *ped = *(uint8_t *volatile *)(base + GTA6_RVA_LOCAL_PLAYER_PED);
    uint8_t *veh = *(uint8_t *volatile *)(base + GTA6_RVA_LOCAL_PLAYER_VEH);
    if (!ped || !veh ||
        !vma_ok(base, &s->vma, (uint64_t)ped, 0xA0u, SCE_KERNEL_PROT_CPU_READ) ||
        !vma_ok(base, &s->vma, (uint64_t)veh, 0xA0u, SCE_KERNEL_PROT_CPU_READ))
        return false;
    uint32_t vh = handle_of(veh);
    uint32_t slot = vh & 0x1FFFFu;
    if (!vh || slot == 0x1FFFFu || ((vh >> 17) & 0x1Fu) != GTA6_HANDLE_TYPE_VEHICLE)
        return false;

    uint64_t pool_ptr = base + GTA6_RVA_ENTITY_POOLS + (uint64_t)GTA6_HANDLE_TYPE_VEHICLE * 8u;
    if (!vma_ok(base, &s->vma, pool_ptr, 8u, SCE_KERNEL_PROT_CPU_READ))
        return false;
    uint8_t *pool = *(uint8_t *volatile *)pool_ptr;
    if (!pool || !vma_ok(base, &s->vma, (uint64_t)pool, 0x30u, SCE_KERNEL_PROT_CPU_READ))
        return false;
    uint8_t *pbase = *(uint8_t *const *)(pool + GTA6_POOL_BASE_OFF);
    uint32_t stride = *(const uint32_t *)(pool + GTA6_POOL_STRIDE_OFF);
    uint32_t cap = *(const uint32_t *)(pool + GTA6_POOL_CAP_OFF);
    if (!pbase || !stride || slot >= cap || pbase + (uint64_t)slot * stride != veh)
        return false;

    float pp[3];
    read_pos(s, ped, pp);
    read_pos(s, veh, out_pos);
    float dx = pp[0] - out_pos[0], dy = pp[1] - out_pos[1], dz = pp[2] - out_pos[2];
    float c9 = *(const volatile float *)&s->c_9;
    if (dx * dx + dy * dy + dz * dz >= c9)
        return false;

    void *lock = (void *)(base + GTA6_RVA_PHYSICS_LOCK_SINGLETON);
    ((LockFn)(base + GTA6_RVA_PHYSICS_LOCK))(lock);
    uint8_t *phys = ((GetPhysFn)(base + GTA6_RVA_GET_PHYSICS_COLLIDER))(vh);
    ((LockFn)(base + GTA6_RVA_PHYSICS_UNLOCK))(lock);
    if (!phys || !vma_ok(base, &s->vma, (uint64_t)phys, 0x10u, SCE_KERNEL_PROT_CPU_READ))
        return false;

    *out_veh = veh;
    return true;
}

__attribute__((section(".cave.entry"), used))
int32_t PadReadStateHook(int32_t handle, Ps5PadData *data)
{
    FlightShared *s = get_shared_ptr();
    uint64_t orig_addr = s->orig_pad_read_state;
    if (!orig_addr)
        return -1;
    int32_t ret = ((PadReadStateFn)orig_addr)(handle, data);

    if (!s->ready || s->magic != FLIGHT_SHARED_MAGIC || !s->eboot_base)
        return ret;

    s->hook_calls = s->hook_calls + 1u;
    if (ret != 0 || !data || !data->connected)
        return ret;

    int32_t primary = s->primary_pad_handle;
    if (primary < 0 || (handle != primary && data->buttons != 0u)) {
        s->primary_pad_handle = handle;
        primary = handle;
    }
    if (handle != primary)
        return ret;

    uint32_t raw_buttons = data->buttons;
    uint8_t raw_lx = data->lx;
    uint8_t raw_ly = data->ly;
    uint32_t blk = s->pad_block_mask;
    if (blk) {
        data->buttons = raw_buttons & ~(blk & UINT32_C(0x7FFFFFFF));
        if ((blk & FLIGHT_PAD_MASK_LSTICK) && s->in_gameplay && s->veh_valid &&
            !(raw_buttons & UINT32_C(0x00000480))) {
            data->lx = 128u;
            data->ly = 128u;
        }
    }

    if (__atomic_exchange_n(&s->in_tick, 1u, __ATOMIC_ACQ_REL) != 0u)
        return ret;

    uint64_t base = s->eboot_base;
    uint64_t now_us = 0;
    bool run_tick = true;
    if (s->fn_get_process_time) {
        now_us = ((GetProcessTimeFn)s->fn_get_process_time)();
        if (s->last_tick_us != 0u && now_us >= s->last_tick_us && (now_us - s->last_tick_us) < 6000u)
            run_tick = false;
        else
            s->last_tick_us = now_us;
    } else {
        uint32_t fus = *(const volatile uint32_t *)(base + GTA6_RVA_FRAME_TIME_US);
        if (fus < 4000u || fus > 50000u) fus = 16667u;
        now_us = s->last_tick_us + fus;
        s->last_tick_us = now_us;
    }

    if (run_tick) {
        bool in_game = (*(const volatile uint32_t *)(base + GTA6_RVA_GAME_STATE_FLAGS) == GTA6_GAME_STATE_FREE_ROAM);
        uint8_t *veh = 0;
        float cz = *(const volatile float *)&s->c_zero;
        float pos[3] = {cz, cz, cz};
        bool has_veh = in_game && valid_player_veh(s, &veh, pos);

        uint32_t cseq = s->cmd_seq;
        if (cseq != s->applied_seq) {
            uint32_t flags = s->cmd.flags;
            if (has_veh && (uint64_t)veh == s->cmd.veh_ptr && handle_of(veh) == s->cmd.veh_handle) {
                if (flags & CAVE_APPLY_XFORM)
                    set_xform(s, veh, s->cmd.xform, pos[0], pos[1], pos[2] + s->cmd.z_nudge);
                if (flags & CAVE_APPLY_VEL)
                    set_vel(s, veh, s->cmd.vel[0], s->cmd.vel[1], s->cmd.vel[2]);
                if (flags & CAVE_APPLY_REPAIR)
                    repair_parts(s, s->cmd.veh_handle);
            }
            if ((flags & CAVE_APPLY_NPCS) && in_game) {
                uint32_t nc = s->cmd.npc_count;
                if (nc > FLIGHT_MAX_NPC_CMDS) nc = FLIGHT_MAX_NPC_CMDS;
                for (uint32_t i = 0; i < nc; ++i) {
                    uint8_t *np = (uint8_t *)s->cmd.npcs[i].ptr;
                    if (np && vma_ok(base, &s->vma, (uint64_t)np, 0xA0u, SCE_KERNEL_PROT_CPU_READ) &&
                        handle_of(np) == s->cmd.npcs[i].handle) {
                        set_vel(s, np, s->cmd.npcs[i].vx, s->cmd.npcs[i].vy, s->cmd.npcs[i].vz);
                    }
                }
            }
            s->applied_seq = cseq;
        }

        s->pad.buttons = raw_buttons;
        s->pad.lx = raw_lx;
        s->pad.ly = raw_ly;
        s->pad.rx = data->rx;
        s->pad.ry = data->ry;
        s->pad.l2 = data->l2;
        s->pad.r2 = data->r2;
        s->pad.connected = data->connected;
        s->now_us = now_us;
        s->in_gameplay = in_game ? 1u : 0u;
        s->veh_valid = has_veh ? 1u : 0u;
        if (has_veh) {
            s->veh_ptr = (uint64_t)veh;
            s->veh_handle = handle_of(veh);
            read_pos(s, veh, s->veh_pos);
            const float *xf = (const float *)(veh + GTA6_ENT_XFORM_OFF);
            for (uint32_t i = 0; i < 12u; ++i)
                s->veh_xform[i] = xf[i];
        } else {
            s->veh_ptr = 0u;
            s->veh_handle = 0u;
        }
        s->frame_seq = s->frame_seq + 1u;
    }

    __atomic_store_n(&s->in_tick, 0u, __ATOMIC_RELEASE);
    return ret;
}
