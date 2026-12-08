#define _POSIX_C_SOURCE 200809L
#include "fmath.h"
#include "game_flight_tick.h"
#include "gta6_offsets.h"
#include "http.h"
#include "ps5_injector.h"

#include <arpa/inet.h>
#include <math.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        exit(1); \
    } \
} while (0)

static void test_fmath_accuracy(void)
{
    for (int i = -720; i <= 720; i += 7) {
        float a = (float)i * (FM_PI / 180.0f);
        CHECK(fabsf(fm_sinf(a) - sinf(a)) < 1e-4f);
        CHECK(fabsf(fm_cosf(a) - cosf(a)) < 1e-4f);
    }
    for (int i = -60; i <= 60; i += 5) {
        float a = (float)i * (FM_PI / 180.0f);
        CHECK(fabsf(fm_tanf(a) - tanf(a)) < 5e-4f);
    }
    for (int i = -100; i <= 100; i += 5) {
        float x = (float)i / 100.0f;
        CHECK(fabsf(fm_asinf(x) - asinf(x)) < 5e-4f);
    }
    for (int iy = -10; iy <= 10; iy += 3) {
        for (int ix = -10; ix <= 10; ix += 3) {
            if (ix == 0 && iy == 0) continue;
            float d = fm_wrap_pi(fm_atan2f((float)iy, (float)ix) - atan2f((float)iy, (float)ix));
            CHECK(fabsf(d) < 5e-4f);
        }
    }
    CHECK(fabsf(fm_sqrtf(0.0f)) < 1e-6f);
    CHECK(fabsf(fm_sqrtf(144.0f) - 12.0f) < 1e-5f);
}

static void test_basis_roundtrip(void)
{
    const float headings[] = {-2.7f, -1.1f, 0.0f, 0.8f, 2.9f};
    const float pitches[]  = {-0.6f, -0.2f, 0.0f, 0.3f, 0.7f};
    const float banks[]    = {-0.9f, -0.3f, 0.0f, 0.4f, 0.85f};
    for (size_t ih = 0; ih < 5; ++ih) {
        for (size_t ip = 0; ip < 5; ++ip) {
            for (size_t ib = 0; ib < 5; ++ib) {
                CarState c = {.heading = headings[ih], .pitch = pitches[ip], .bank = banks[ib]};
                Basis b = flight_basis(&c);
                float h = 0, p = 0, bk = 0;
                flight_angles_from_basis(b, 0.0f, &h, &p, &bk);
                CHECK(fabsf(fm_wrap_pi(h - c.heading)) < 2e-3f);
                CHECK(fabsf(p - c.pitch) < 2e-3f);
                CHECK(fabsf(fm_wrap_pi(bk - c.bank)) < 2e-3f);

                float m[12];
                flight_basis_to_matrix(b, m);
                CHECK(fabsf(m[0] - b.right.x) < 1e-6f);
                CHECK(fabsf(m[4] - b.forward.x) < 1e-6f);
                CHECK(fabsf(m[10] - b.up.z) < 1e-6f);
            }
        }
    }
}

static void test_zero_gap_scanner(void)
{
    uint8_t region[8192];
    memset(region, 0, sizeof(region));
    // Simulate VI-Patch occupying 0x000..0x5FF and 0x1880..0x1FFF.
    memset(region, 0x90, 0x600);
    memset(region + 0x1880, 0xCC, sizeof(region) - 0x1880);

    size_t gap = ps5_find_zero_gap(region, sizeof(region), 2832u, 16u, 16u);
    CHECK(gap != (size_t)-1);
    CHECK((gap & 15u) == 0u);
    CHECK(gap >= 0x610u);
    CHECK(gap + 2832u + 16u <= 0x1880u);

    // Must reject when no contiguous run fits.
    size_t too_big = ps5_find_zero_gap(region, sizeof(region), 5000u, 16u, 16u);
    CHECK(too_big == (size_t)-1);

    // Boats (lanchas), helicopters, and planes must be excluded from Flying Cars,
    // while cars/land vehicles remain enabled.
    CHECK(!ps5_vehicle_vtable_excluded(GTA6_VTBL_VEH_AUTOMOBILE));
    CHECK(ps5_vehicle_vtable_excluded(GTA6_VTBL_VEH_BOAT));
    CHECK(ps5_vehicle_vtable_excluded(GTA6_VTBL_VEH_HELI));
    CHECK(ps5_vehicle_vtable_excluded(GTA6_VTBL_VEH_PLANE));
}

static void test_simulated_gta6_flight_lifecycle(void)
{
    GameFlightState st;
    game_flight_init(&st);

    // Simulated GTA VI car: starts on flat ground (z = 10.0), heading +Y, 0 m/s.
    float px = 0.0f, py = 0.0f, pz = 10.0f;
    float vx = 0.0f, vy = 26.0f, vz = 0.0f; // driving fast on freeway (93.6 km/h)
    CarState sim_orient = {.heading = 0.0f, .pitch = 0.0f, .bank = 0.0f};
    Basis basis = flight_basis(&sim_orient);

    uint64_t now_us = 1000000u;
    const float dt = FLIGHT_DT;

    // 1. Toggle flight ON via L1 + R1 + Up, verify UP is masked from GTA VI.
    CavePadSample pad = {
        .buttons = GAME_PAD_L1 | GAME_PAD_R1 | GAME_PAD_UP,
        .lx = 128, .ly = 128, .rx = 128, .ry = 128, .l2 = 0, .r2 = 255, .connected = 1
    };
    GameVehicleSnapshot veh = {
        .ptr = 0x200010000ULL, .handle = 0x00040012u,
        .x = px, .y = py, .z = pz, .basis = basis, .valid = true
    };
    GameFlightCommand cmd = game_flight_tick(&st, &pad, true, &veh, NULL, 0, dt, now_us);
    CHECK(st.flight.enabled);
    CHECK(st.toggle_seq == 1u);
    CHECK((cmd.pad_block_mask & GAME_PAD_UP) != 0u);
    CHECK(cmd.apply_flags == 0u); // stick centered on ground -> zero interference!

    // 2. Release chord, drive fast with neutral stick: still zero interference on wheels.
    pad.buttons = 0;
    for (int i = 0; i < 10; ++i) {
        now_us += 16667u;
        px += vx * dt; py += vy * dt;
        veh.x = px; veh.y = py; veh.z = pz; veh.basis = basis;
        cmd = game_flight_tick(&st, &pad, true, &veh, NULL, 0, dt, now_us);
        CHECK(st.flight.phase == GROUND);
        CHECK(st.car.on_wheels);
        CHECK(cmd.apply_flags == 0u);
    }

    // 3. Pull back on left stick (ly = 255) with full R2 throttle -> ROTATE -> FLYING!
    pad.ly = 255;
    pad.r2 = 255;
    float max_alt = pz;
    bool saw_rotate = false, saw_flying = false;
    for (int i = 0; i < 240; ++i) {
        now_us += 16667u;
        // Simulate GTA VI physics step: gravity + ground plane at z = 10.0.
        vz -= FLIGHT_GRAVITY * dt;
        px += vx * dt; py += vy * dt; pz += vz * dt;
        if (pz < 10.0f) { pz = 10.0f; if (vz < 0.0f) vz = 0.0f; }

        veh.x = px; veh.y = py; veh.z = pz; veh.basis = basis;
        cmd = game_flight_tick(&st, &pad, true, &veh, NULL, 0, dt, now_us);
        if (st.flight.phase == ROTATE) saw_rotate = true;
        if (st.flight.phase == FLYING) saw_flying = true;
        if (cmd.apply_flags & CAVE_APPLY_XFORM) {
            basis.right   = (Vec3){cmd.xform[0], cmd.xform[1], cmd.xform[2]};
            basis.forward = (Vec3){cmd.xform[4], cmd.xform[5], cmd.xform[6]};
            basis.up      = (Vec3){cmd.xform[8], cmd.xform[9], cmd.xform[10]};
            pz += cmd.z_nudge;
        }
        if (cmd.apply_flags & CAVE_APPLY_VEL) {
            vx = cmd.vel[0]; vy = cmd.vel[1]; vz = cmd.vel[2];
        }
        if (pz > max_alt) max_alt = pz;
    }
    CHECK(saw_rotate);
    CHECK(saw_flying);
    CHECK(!st.car.on_wheels);
    CHECK(max_alt > 25.0f);

    // 4. Bank right (lx = 240, ly = 140) and verify crisp coordinated right turn.
    float heading_before = st.car.heading;
    pad.lx = 240; pad.ly = 140;
    for (int i = 0; i < 60; ++i) {
        now_us += 16667u;
        vz -= FLIGHT_GRAVITY * dt;
        px += vx * dt; py += vy * dt; pz += vz * dt;
        if (pz < 10.0f) { pz = 10.0f; if (vz < 0.0f) vz = 0.0f; }
        veh.x = px; veh.y = py; veh.z = pz; veh.basis = basis;
        cmd = game_flight_tick(&st, &pad, true, &veh, NULL, 0, dt, now_us);
        CHECK((cmd.pad_block_mask & FLIGHT_PAD_MASK_LSTICK) != 0u);
        if (cmd.apply_flags & CAVE_APPLY_XFORM) {
            basis.right   = (Vec3){cmd.xform[0], cmd.xform[1], cmd.xform[2]};
            basis.forward = (Vec3){cmd.xform[4], cmd.xform[5], cmd.xform[6]};
            basis.up      = (Vec3){cmd.xform[8], cmd.xform[9], cmd.xform[10]};
        }
        if (cmd.apply_flags & CAVE_APPLY_VEL) {
            vx = cmd.vel[0]; vy = cmd.vel[1]; vz = cmd.vel[2];
        }
    }
    CHECK(st.car.bank > 0.38f);
    CHECK(fm_wrap_pi(st.car.heading - heading_before) > 0.60f);

    // 5. Release stick & throttle -> GLIDE down to touchdown + soft-landing repair!
    pad.lx = 128; pad.ly = 128; pad.r2 = 0; pad.l2 = 0;
    bool landed = false, repaired_in_air = false;
    float impact_vz = 0.0f;
    for (int i = 0; i < 5400 && !landed; ++i) {
        now_us += 16667u;
        vz -= FLIGHT_GRAVITY * dt;
        px += vx * dt; py += vy * dt; pz += vz * dt;
        if (pz < 10.0f) {
            impact_vz = fminf(impact_vz, vz);
            pz = 10.0f;
            vz = 0.0f;
        }
        veh.x = px; veh.y = py; veh.z = pz; veh.basis = basis;
        cmd = game_flight_tick(&st, &pad, true, &veh, NULL, 0, dt, now_us);
        if ((cmd.apply_flags & CAVE_APPLY_REPAIR) && pz > 10.0f)
            repaired_in_air = true;
        if (cmd.apply_flags & CAVE_APPLY_XFORM) {
            basis.right   = (Vec3){cmd.xform[0], cmd.xform[1], cmd.xform[2]};
            basis.forward = (Vec3){cmd.xform[4], cmd.xform[5], cmd.xform[6]};
            basis.up      = (Vec3){cmd.xform[8], cmd.xform[9], cmd.xform[10]};
        }
        if (cmd.apply_flags & CAVE_APPLY_VEL) {
            vx = cmd.vel[0]; vy = cmd.vel[1]; vz = cmd.vel[2];
        }
        if (st.car.on_wheels)
            landed = true;
    }
    CHECK(landed);
    CHECK(pz == 10.0f);
    CHECK(impact_vz < 0.0f && impact_vz > -2.0f);
    CHECK(repaired_in_air);
    CHECK(cmd.apply_flags & CAVE_APPLY_REPAIR);
    GameFlightState disabled = st;
    disabled.soft_landing = false;
    cmd = game_flight_tick(&disabled, &pad, true, &veh, NULL, 0, dt, now_us + 100000u);
    CHECK(cmd.apply_flags == 0);
    GameFlightState switched = st;
    GameVehicleSnapshot other = veh;
    other.handle++;
    cmd = game_flight_tick(&switched, &pad, true, &other, NULL, 0, dt, now_us + 100000u);
    CHECK(cmd.apply_flags == 0);
    for (unsigned i = 1; i <= 10; ++i) {
        now_us += 100000u;
        cmd = game_flight_tick(&st, &pad, true, &veh, NULL, 0, dt, now_us);
        CHECK(cmd.apply_flags == (i < 10 ? CAVE_APPLY_REPAIR : 0u));
    }

    // 6. Test bumped NPC cars float toggle (L1 + R1 + Right).
    pad.buttons = GAME_PAD_L1 | GAME_PAD_R1 | GAME_PAD_RIGHT;
    pad.r2 = 255;
    GameNpcVehicle npc = {
        .ptr = 0x200020000ULL, .handle = 0x00040099u,
        .x = px + 2.0f, .y = py + 2.0f, .z = pz, .dist_sq = 8.0f
    };
    now_us += 16667u;
    px += basis.forward.x * 0.4f;
    py += basis.forward.y * 0.4f;
    veh.x = px; veh.y = py; veh.z = pz; veh.basis = basis;
    cmd = game_flight_tick(&st, &pad, true, &veh, &npc, 1, dt, now_us);
    CHECK(st.npc_float);
    CHECK(st.npc_float_seq == 1u);
    CHECK((cmd.apply_flags & CAVE_APPLY_NPCS) != 0u);
    CHECK(cmd.npc_count == 1u);
    CHECK(cmd.npcs[0].handle == npc.handle);
    CHECK(cmd.npcs[0].vz > 1.0f);

    // 7. Offline safety lock immediately suppresses all physics writes.
    st.offline_ok = false;
    pad.buttons = 0;
    now_us += 16667u;
    cmd = game_flight_tick(&st, &pad, true, &veh, &npc, 1, dt, now_us);
    CHECK(cmd.apply_flags == 0u);
}

static void test_ps5_30fps_async_takeoff_and_steering(void)
{
    GameFlightState st;
    game_flight_init(&st);
    st.async_pipeline = true;
    st.flight.enabled = true;

    const float dt = 1.0f / 30.0f;
    const uint64_t dt_us = 33333u;
    uint64_t now_us = 1000000u;

    // Start at moderate city speed (16 m/s = 58 km/h) on a slight downhill grade (vz = -1.0 m/s).
    float px = 0.0f, py = 0.0f, pz = 20.0f;
    float vx = 0.0f, vy = 16.0f, vz = -1.0f;
    float ground_z = 20.0f;
    CarState sim_orient = {.heading = 0.0f, .pitch = 0.0f, .bank = 0.0f};
    Basis basis = flight_basis(&sim_orient);

    CavePadSample pad = {.lx = 128, .ly = 128, .rx = 128, .ry = 128, .l2 = 0, .r2 = 255, .connected = 1};
    GameFlightCommand pending = {0};

    // Prime ground velocity for 5 frames on the downhill road, then simulate a 4-frame
    // hill/wave drop (-3.5 m/s) with neutral stick: must NOT falsely launch into flight.
    for (int i = 0; i < 9; ++i) {
        now_us += dt_us;
        float drop = (i >= 5) ? 3.5f : 1.0f;
        ground_z -= drop * dt;
        px += vx * dt; py += vy * dt; pz = ground_z;
        GameVehicleSnapshot veh = {.ptr = 1, .handle = 1, .x = px, .y = py, .z = pz, .basis = basis, .valid = true};
        pending = game_flight_tick(&st, &pad, true, &veh, NULL, 0, dt, now_us);
        CHECK(st.car.on_wheels);
        CHECK(pending.apply_flags == 0u);
        CHECK((pending.pad_block_mask & FLIGHT_PAD_MASK_LSTICK) == 0u);
    }

    // 1. Pull back on left stick: must lift off smoothly in < 0.4s even against stiff suspension.
    pad.ly = 255;
    int takeoff_frame = -1;
    for (int i = 0; i < 50; ++i) {
        now_us += dt_us;
        // GTA VI 30fps physics step from previous frame (gravity + stiff wheel suspension near ground).
        vz -= FLIGHT_GRAVITY * dt;
        px += vx * dt; py += vy * dt; pz += vz * dt;
        if (pz < ground_z) {
            pz = ground_z;
            if (vz < 0.0f) vz = 0.0f;
            float h, p, b;
            flight_angles_from_basis(basis, 0.0f, &h, &p, &b);
            CarState flat = {.heading = h, .pitch = p * 0.25f, .bank = b * 0.25f};
            basis = flight_basis(&flat);
        }

        // Apply previous frame's command at the start of PadReadStateHook (real PS5 1-frame IPC delay).
        if (pending.apply_flags & CAVE_APPLY_XFORM) {
            basis.right   = (Vec3){pending.xform[0], pending.xform[1], pending.xform[2]};
            basis.forward = (Vec3){pending.xform[4], pending.xform[5], pending.xform[6]};
            basis.up      = (Vec3){pending.xform[8], pending.xform[9], pending.xform[10]};
            pz += pending.z_nudge;
        }
        if (pending.apply_flags & CAVE_APPLY_VEL) {
            vx = pending.vel[0]; vy = pending.vel[1]; vz = pending.vel[2];
        }

        // Snapshot right after applying pending command (matching game_cave.c).
        GameVehicleSnapshot veh = {.ptr = 1, .handle = 1, .x = px, .y = py, .z = pz, .basis = basis, .valid = true};
        pending = game_flight_tick(&st, &pad, true, &veh, NULL, 0, dt, now_us);

        if (!st.car.on_wheels && takeoff_frame < 0)
            takeoff_frame = i;
    }
    CHECK(takeoff_frame >= 0 && takeoff_frame < 12);
    CHECK(!st.car.on_wheels);
    CHECK(pz > ground_z + 6.0f);
    CHECK((pending.pad_block_mask & FLIGHT_PAD_MASK_LSTICK) != 0u);

    // 2. Center stick + hold R2: must cruise smoothly with zero 15 Hz vertical oscillation.
    pad.ly = 128;
    float prev_vz = vz;
    int sign_flips = 0;
    float prev_dvz = 0.0f;
    for (int i = 0; i < 30; ++i) {
        now_us += dt_us;
        vz -= FLIGHT_GRAVITY * dt;
        px += vx * dt; py += vy * dt; pz += vz * dt;
        if (pending.apply_flags & CAVE_APPLY_XFORM) {
            basis.right   = (Vec3){pending.xform[0], pending.xform[1], pending.xform[2]};
            basis.forward = (Vec3){pending.xform[4], pending.xform[5], pending.xform[6]};
            basis.up      = (Vec3){pending.xform[8], pending.xform[9], pending.xform[10]};
        }
        if (pending.apply_flags & CAVE_APPLY_VEL) {
            vx = pending.vel[0]; vy = pending.vel[1]; vz = pending.vel[2];
        }
        float dvz = vz - prev_vz;
        if (i > 4 && fabsf(dvz) > 0.15f && fabsf(prev_dvz) > 0.15f && dvz * prev_dvz < 0.0f)
            sign_flips++;
        prev_dvz = dvz;
        prev_vz = vz;

        GameVehicleSnapshot veh = {.ptr = 1, .handle = 1, .x = px, .y = py, .z = pz, .basis = basis, .valid = true};
        pending = game_flight_tick(&st, &pad, true, &veh, NULL, 0, dt, now_us);
    }
    CHECK(sign_flips == 0);

    // 3. Full right stick for 1.0s (30 frames): must carve > 70 deg right with tight velocity tracking.
    float h0 = st.car.heading;
    float alt0 = pz;
    pad.lx = 255;
    for (int i = 0; i < 30; ++i) {
        now_us += dt_us;
        vz -= FLIGHT_GRAVITY * dt;
        px += vx * dt; py += vy * dt; pz += vz * dt;
        if (pending.apply_flags & CAVE_APPLY_XFORM) {
            basis.right   = (Vec3){pending.xform[0], pending.xform[1], pending.xform[2]};
            basis.forward = (Vec3){pending.xform[4], pending.xform[5], pending.xform[6]};
            basis.up      = (Vec3){pending.xform[8], pending.xform[9], pending.xform[10]};
        }
        if (pending.apply_flags & CAVE_APPLY_VEL) {
            vx = pending.vel[0]; vy = pending.vel[1]; vz = pending.vel[2];
        }
        GameVehicleSnapshot veh = {.ptr = 1, .handle = 1, .x = px, .y = py, .z = pz, .basis = basis, .valid = true};
        pending = game_flight_tick(&st, &pad, true, &veh, NULL, 0, dt, now_us);
    }
    float turned = fm_wrap_pi(st.car.heading - h0);
    float sh = sinf(st.car.heading), ch = cosf(st.car.heading);
    float hfwd = vx * sh + vy * ch;
    float hslip = fabsf(vx * ch - vy * sh);
    CHECK(turned > 0.85f);
    CHECK(hfwd > 18.0f);
    CHECK(hslip < hfwd * 0.25f); // tight carving, minimal sideways crabbing
    CHECK(pz > alt0 - 4.0f);     // banked turn holds altitude cleanly
}

static void test_pause_radio_and_non_ufo_landing(void)
{
    GameFlightState st;
    game_flight_init(&st);
    st.async_pipeline = true;
    st.flight.enabled = true;

    const float dt = 1.0f / 30.0f;
    const uint64_t dt_us = 33333u;
    uint64_t now_us = 1000000u;

    // Flying level at 120 m altitude, 34 m/s forward (+Y).
    float px = 0.0f, py = 0.0f, pz = 120.0f;
    float vx = 0.0f, vy = 34.0f, vz = 0.0f;
    CarState so = {0};
    Basis basis = flight_basis(&so);
    CavePadSample pad = {.lx = 128, .ly = 128, .rx = 128, .ry = 128, .l2 = 0, .r2 = 255, .connected = 1};
    GameFlightCommand pending = {0};

    // Establish airborne cruise for 10 frames.
    st.tracked_veh_ptr = 1;
    st.tracked_veh_handle = 1;
    st.car.on_wheels = false;
    for (int i = 0; i < 10; ++i) {
        now_us += dt_us;
        vz -= FLIGHT_GRAVITY * dt;
        px += vx * dt; py += vy * dt; pz += vz * dt;
        if (pending.apply_flags & CAVE_APPLY_XFORM) {
            basis.right   = (Vec3){pending.xform[0], pending.xform[1], pending.xform[2]};
            basis.forward = (Vec3){pending.xform[4], pending.xform[5], pending.xform[6]};
            basis.up      = (Vec3){pending.xform[8], pending.xform[9], pending.xform[10]};
        }
        if (pending.apply_flags & CAVE_APPLY_VEL) { vx = pending.vel[0]; vy = pending.vel[1]; vz = pending.vel[2]; }
        GameVehicleSnapshot veh = {.ptr = 1, .handle = 1, .x = px, .y = py, .z = pz, .basis = basis, .valid = true};
        pending = game_flight_tick(&st, &pad, true, &veh, NULL, 0, dt, now_us);
    }
    CHECK(!st.car.on_wheels);
    float alt_before_pause = pz;

    // 1. Pause menu (in_gameplay == false, veh invalid) for 30 frames, then unpause.
    for (int i = 0; i < 30; ++i) {
        now_us += dt_us;
        GameVehicleSnapshot empty = {0};
        pending = game_flight_tick(&st, &pad, false, &empty, NULL, 0, dt, now_us);
        CHECK(pending.apply_flags == 0u);
        CHECK(pending.pad_block_mask == 0u);
        CHECK(!st.car.on_wheels); // MUST stay airborne across pause!
    }
    // Resume for 15 frames: must stay airborne and hold altitude cleanly.
    for (int i = 0; i < 15; ++i) {
        now_us += dt_us;
        vz -= FLIGHT_GRAVITY * dt;
        px += vx * dt; py += vy * dt; pz += vz * dt;
        if (pending.apply_flags & CAVE_APPLY_XFORM) {
            basis.right   = (Vec3){pending.xform[0], pending.xform[1], pending.xform[2]};
            basis.forward = (Vec3){pending.xform[4], pending.xform[5], pending.xform[6]};
            basis.up      = (Vec3){pending.xform[8], pending.xform[9], pending.xform[10]};
        }
        if (pending.apply_flags & CAVE_APPLY_VEL) { vx = pending.vel[0]; vy = pending.vel[1]; vz = pending.vel[2]; }
        GameVehicleSnapshot veh = {.ptr = 1, .handle = 1, .x = px, .y = py, .z = pz, .basis = basis, .valid = true};
        pending = game_flight_tick(&st, &pad, true, &veh, NULL, 0, dt, now_us);
        CHECK(!st.car.on_wheels);
    }
    CHECK(pz > alt_before_pause - 2.0f);
    CHECK(vy > 28.0f);

    // 2. Frozen-physics pause while GameStateFlags stays free-roam for 30 frames.
    float alt_before_freeze = pz;
    for (int i = 0; i < 30; ++i) {
        now_us += dt_us;
        GameVehicleSnapshot veh = {.ptr = 1, .handle = 1, .x = px, .y = py, .z = pz, .basis = basis, .valid = true};
        pending = game_flight_tick(&st, &pad, true, &veh, NULL, 0, dt, now_us);
        CHECK(pending.apply_flags == 0u);
        CHECK(!st.car.on_wheels);
    }
    for (int i = 0; i < 15; ++i) {
        now_us += dt_us;
        vz -= FLIGHT_GRAVITY * dt;
        px += vx * dt; py += vy * dt; pz += vz * dt;
        if (pending.apply_flags & CAVE_APPLY_XFORM) {
            basis.right   = (Vec3){pending.xform[0], pending.xform[1], pending.xform[2]};
            basis.forward = (Vec3){pending.xform[4], pending.xform[5], pending.xform[6]};
            basis.up      = (Vec3){pending.xform[8], pending.xform[9], pending.xform[10]};
        }
        if (pending.apply_flags & CAVE_APPLY_VEL) { vx = pending.vel[0]; vy = pending.vel[1]; vz = pending.vel[2]; }
        GameVehicleSnapshot veh = {.ptr = 1, .handle = 1, .x = px, .y = py, .z = pz, .basis = basis, .valid = true};
        pending = game_flight_tick(&st, &pad, true, &veh, NULL, 0, dt, now_us);
        CHECK(!st.car.on_wheels);
    }
    CHECK(pz > alt_before_freeze - 2.0f);
    CHECK(vy > 28.0f);

    // 3. Radio wheel slow-motion (0.15x game time) + D-Pad Left held + stick deflected down + R2 released.
    float alt_before_radio = pz;
    pad.buttons = GAME_PAD_LEFT;
    pad.ly = 0; // stick pushed up while picking station -> must NOT dive!
    pad.r2 = 0;
    const float slow_scale = 0.15f;
    for (int i = 0; i < 30; ++i) {
        now_us += dt_us;
        vz -= FLIGHT_GRAVITY * (dt * slow_scale);
        px += vx * (dt * slow_scale); py += vy * (dt * slow_scale); pz += vz * (dt * slow_scale);
        if (pending.apply_flags & CAVE_APPLY_XFORM) {
            basis.right   = (Vec3){pending.xform[0], pending.xform[1], pending.xform[2]};
            basis.forward = (Vec3){pending.xform[4], pending.xform[5], pending.xform[6]};
            basis.up      = (Vec3){pending.xform[8], pending.xform[9], pending.xform[10]};
        }
        if (pending.apply_flags & CAVE_APPLY_VEL) { vx = pending.vel[0]; vy = pending.vel[1]; vz = pending.vel[2]; }
        GameVehicleSnapshot veh = {.ptr = 1, .handle = 1, .x = px, .y = py, .z = pz, .basis = basis, .valid = true};
        pending = game_flight_tick(&st, &pad, true, &veh, NULL, 0, dt, now_us);
        CHECK(!st.car.on_wheels);
        CHECK((pending.pad_block_mask & FLIGHT_PAD_MASK_LSTICK) == 0u);
    }
    // Release radio wheel back to 1.0x speed: airspeed & altitude must be fully preserved!
    pad.buttons = 0;
    pad.ly = 128;
    pad.r2 = 255;
    for (int i = 0; i < 15; ++i) {
        now_us += dt_us;
        vz -= FLIGHT_GRAVITY * dt;
        px += vx * dt; py += vy * dt; pz += vz * dt;
        if (pending.apply_flags & CAVE_APPLY_XFORM) {
            basis.right   = (Vec3){pending.xform[0], pending.xform[1], pending.xform[2]};
            basis.forward = (Vec3){pending.xform[4], pending.xform[5], pending.xform[6]};
            basis.up      = (Vec3){pending.xform[8], pending.xform[9], pending.xform[10]};
        }
        if (pending.apply_flags & CAVE_APPLY_VEL) { vx = pending.vel[0]; vy = pending.vel[1]; vz = pending.vel[2]; }
        GameVehicleSnapshot veh = {.ptr = 1, .handle = 1, .x = px, .y = py, .z = pz, .basis = basis, .valid = true};
        pending = game_flight_tick(&st, &pad, true, &veh, NULL, 0, dt, now_us);
        CHECK(!st.car.on_wheels);
    }
    CHECK(vy > 25.0f);
    CHECK(pz > alt_before_radio - 3.0f);

    // 4. Fully stopped in mid-air (0 m/s forward): must drop with real gravity, NOT hover like a UFO.
    vx = 0.0f; vy = 0.0f; vz = 0.0f;
    st.car.velocity = (Vec3){0.0f, 0.0f, 0.0f};
    st.has_cmd_vel = false;
    st.has_prev_cmd_vel = false;
    pad.r2 = 0;
    pad.l2 = 0;
    float min_vz = 0.0f;
    for (int i = 0; i < 30; ++i) {
        now_us += dt_us;
        vz -= FLIGHT_GRAVITY * dt;
        px += vx * dt; py += vy * dt; pz += vz * dt;
        if (pending.apply_flags & CAVE_APPLY_VEL) { vx = pending.vel[0]; vy = pending.vel[1]; vz = pending.vel[2]; }
        GameVehicleSnapshot veh = {.ptr = 1, .handle = 1, .x = px, .y = py, .z = pz, .basis = basis, .valid = true};
        pending = game_flight_tick(&st, &pad, true, &veh, NULL, 0, dt, now_us);
        if (vz < min_vz) min_vz = vz;
    }
    CHECK(min_vz < -4.5f); // real gravity drop, no -1.5 m/s UFO hover!

    // 5. Airborne Cruise Control: L3 engages, holds speed & altitude hands-off, L2 cancels.
    vx = 0.0f; vy = 34.0f; vz = 0.0f;
    pz = 140.0f;
    st.car.velocity = (Vec3){0.0f, 34.0f, 0.0f};
    st.forward_mps = 34.0f;
    st.has_prev_pos = false;
    st.has_cmd_vel = false;
    st.has_prev_cmd_vel = false;
    pending = (GameFlightCommand){0};
    pad.buttons = GAME_PAD_L3;
    pad.r2 = 0; pad.l2 = 0; pad.lx = 128; pad.ly = 128;
    for (int i = 0; i < 45; ++i) {
        if (i == 1) pad.buttons = 0;
        now_us += dt_us;
        vz -= FLIGHT_GRAVITY * dt;
        px += vx * dt; py += vy * dt; pz += vz * dt;
        if (pending.apply_flags & CAVE_APPLY_XFORM) {
            basis.right   = (Vec3){pending.xform[0], pending.xform[1], pending.xform[2]};
            basis.forward = (Vec3){pending.xform[4], pending.xform[5], pending.xform[6]};
            basis.up      = (Vec3){pending.xform[8], pending.xform[9], pending.xform[10]};
        }
        if (pending.apply_flags & CAVE_APPLY_VEL) { vx = pending.vel[0]; vy = pending.vel[1]; vz = pending.vel[2]; }
        GameVehicleSnapshot veh = {.ptr = 1, .handle = 1, .x = px, .y = py, .z = pz, .basis = basis, .valid = true};
        pending = game_flight_tick(&st, &pad, true, &veh, NULL, 0, dt, now_us);
        if (i == 0) CHECK((pending.pad_block_mask & GAME_PAD_L3) != 0u);
    }
    CHECK(st.cruise_active);
    CHECK(vy > 30.0f && vy < 38.0f);
    CHECK(fabsf(pz - 140.0f) < 3.0f);
    // Tap L2 brake -> must immediately disengage Cruise Control.
    pad.l2 = 120;
    now_us += dt_us;
    {
        GameVehicleSnapshot veh = {.ptr = 1, .handle = 1, .x = px, .y = py + vy * dt, .z = pz, .basis = basis, .valid = true};
        pending = game_flight_tick(&st, &pad, true, &veh, NULL, 0, dt, now_us);
    }
    CHECK(!st.cruise_active);
}

static void test_repeated_airborne_samples(void)
{
    GameFlightState st;
    game_flight_init(&st);
    CavePadSample pad = {.connected = 1, .lx = 128, .ly = 128};
    GameVehicleSnapshot veh = {.valid = true, .ptr = 1, .handle = 1,
                               .basis = flight_basis(&st.car)};
    game_flight_tick(&st, &pad, true, &veh, NULL, 0, FLIGHT_DT, 0);
    st.flight.enabled = true;
    st.car.on_wheels = false;
    for (unsigned i = 1; i <= 60; ++i) {
        if (i % 2 == 0)
            veh.y += 1.0f; // 30 m/s at 30 physics frames per second.
        GameFlightCommand cmd = game_flight_tick(&st, &pad, true, &veh, NULL, 0,
                                                 FLIGHT_DT, i * 16667u);
        CHECK(!st.car.on_wheels);
        if (i % 2 == 0) {
            CHECK(cmd.apply_flags & CAVE_APPLY_VEL);
            CHECK(fabsf(cmd.vel[1] - 30.0f) < 0.2f);
        } else {
            CHECK(cmd.apply_flags == 0);
        }
    }
}

static void http_roundtrip(FlightHttp *http, GameFlightState *st, uint16_t port,
                           const char *req, char *resp, size_t cap)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    CHECK(fd >= 0);
    struct sockaddr_in sa = {
        .sin_family = AF_INET,
        .sin_addr.s_addr = htonl(INADDR_LOOPBACK),
        .sin_port = htons(port)
    };
    CHECK(connect(fd, (struct sockaddr *)&sa, sizeof(sa)) == 0);
    CHECK(send(fd, req, strlen(req), 0) == (ssize_t)strlen(req));
    for (int i = 0; i < 60; ++i) {
        flight_http_tick_game(http, st, true, 1234u);
        if (http->client < 0 && i > 0)
            break;
        struct timespec ts = {0, 1000000L};
        nanosleep(&ts, NULL);
    }
    ssize_t n = recv(fd, resp, cap - 1, 0);
    CHECK(n > 0);
    resp[n] = '\0';
    close(fd);
}

static void test_http_game_routes(void)
{
    GameFlightState st;
    game_flight_init(&st);
    FlightHttp http = FLIGHT_HTTP_CLOSED;
    CHECK(flight_http_open(&http, INADDR_LOOPBACK, 0));

    struct sockaddr_in bound;
    socklen_t blen = sizeof(bound);
    CHECK(getsockname(http.listener, (struct sockaddr *)&bound, &blen) == 0);
    uint16_t port = ntohs(bound.sin_port);

    char resp[2048];
    http_roundtrip(&http, &st, port, "GET /status HTTP/1.1\r\nHost: ps5\r\n\r\n", resp, sizeof(resp));
    CHECK(strstr(resp, "200 OK") != NULL);
    CHECK(strstr(resp, "\"source\":\"gta6-ps5\"") != NULL);
    CHECK(strstr(resp, "\"attached\":true") != NULL);
    CHECK(strstr(resp, "\"hook_calls\":1234") != NULL);

    http_roundtrip(&http, &st, port, "PUT /tuning/lift/1.35 HTTP/1.1\r\nHost: ps5\r\n\r\n", resp, sizeof(resp));
    CHECK(strstr(resp, "200 OK") != NULL);
    CHECK(fabsf(st.tuning.lift - 1.35f) < 1e-4f);

    http_roundtrip(&http, &st, port, "PUT /toggle/flight/1 HTTP/1.1\r\nHost: ps5\r\n\r\n", resp, sizeof(resp));
    CHECK(strstr(resp, "200 OK") != NULL);
    CHECK(st.flight.enabled);

    http_roundtrip(&http, &st, port, "PUT /toggle/npc_float/1 HTTP/1.1\r\nHost: ps5\r\n\r\n", resp, sizeof(resp));
    CHECK(strstr(resp, "200 OK") != NULL);
    CHECK(st.npc_float);

    http_roundtrip(&http, &st, port, "PUT /toggle/soft_landing/0 HTTP/1.1\r\nHost: ps5\r\n\r\n", resp, sizeof(resp));
    CHECK(strstr(resp, "200 OK") != NULL);
    CHECK(!st.soft_landing);

    http_roundtrip(&http, &st, port, "PUT /toggle/flight/bogus HTTP/1.1\r\nHost: ps5\r\n\r\n", resp, sizeof(resp));
    CHECK(strstr(resp, "400 Bad Request") != NULL);

    flight_http_close(&http);
}

int main(void)
{
    test_fmath_accuracy();
    test_basis_roundtrip();
    test_zero_gap_scanner();
    test_repeated_airborne_samples();
    test_simulated_gta6_flight_lifecycle();
    test_ps5_30fps_async_takeoff_and_steering();
    test_pause_radio_and_non_ufo_landing();
    test_http_game_routes();
    puts("All GTA VI flying-cars game-tick & HTTP tests passed.");
    return 0;
}
