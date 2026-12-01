#define _POSIX_C_SOURCE 200809L
#include "fmath.h"
#include "game_flight_tick.h"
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

    // 4. Bank right (lx = 240, ly = 140) and verify coordinated right turn.
    float heading_before = st.car.heading;
    pad.lx = 240; pad.ly = 140;
    for (int i = 0; i < 150; ++i) {
        now_us += 16667u;
        vz -= FLIGHT_GRAVITY * dt;
        px += vx * dt; py += vy * dt; pz += vz * dt;
        if (pz < 10.0f) { pz = 10.0f; if (vz < 0.0f) vz = 0.0f; }
        veh.x = px; veh.y = py; veh.z = pz; veh.basis = basis;
        cmd = game_flight_tick(&st, &pad, true, &veh, NULL, 0, dt, now_us);
        if (cmd.apply_flags & CAVE_APPLY_XFORM) {
            basis.right   = (Vec3){cmd.xform[0], cmd.xform[1], cmd.xform[2]};
            basis.forward = (Vec3){cmd.xform[4], cmd.xform[5], cmd.xform[6]};
            basis.up      = (Vec3){cmd.xform[8], cmd.xform[9], cmd.xform[10]};
        }
        if (cmd.apply_flags & CAVE_APPLY_VEL) {
            vx = cmd.vel[0]; vy = cmd.vel[1]; vz = cmd.vel[2];
        }
    }
    CHECK(st.car.bank > 0.4f);
    CHECK(fm_wrap_pi(st.car.heading - heading_before) > 0.25f);

    // 5. Release stick & throttle -> GLIDE down to touchdown + soft-landing repair!
    pad.lx = 128; pad.ly = 128; pad.r2 = 0; pad.l2 = 40;
    bool landed = false, repaired = false;
    for (int i = 0; i < 1800 && !landed; ++i) {
        now_us += 16667u;
        vz -= FLIGHT_GRAVITY * dt;
        px += vx * dt; py += vy * dt; pz += vz * dt;
        if (pz < 10.0f) { pz = 10.0f; if (vz < 0.0f) vz = 0.0f; }
        veh.x = px; veh.y = py; veh.z = pz; veh.basis = basis;
        cmd = game_flight_tick(&st, &pad, true, &veh, NULL, 0, dt, now_us);
        if (cmd.apply_flags & CAVE_APPLY_REPAIR) repaired = true;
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
    CHECK(repaired);

    // 6. Test bumped NPC cars float toggle (L1 + R1 + Right).
    pad.buttons = GAME_PAD_L1 | GAME_PAD_R1 | GAME_PAD_RIGHT;
    pad.r2 = 255;
    GameNpcVehicle npc = {
        .ptr = 0x200020000ULL, .handle = 0x00040099u,
        .x = px + 2.0f, .y = py + 2.0f, .z = pz, .dist_sq = 8.0f
    };
    now_us += 16667u;
    px += 0.3f; py += 0.3f;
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
    test_simulated_gta6_flight_lifecycle();
    test_http_game_routes();
    puts("All GTA VI flying-cars game-tick & HTTP tests passed.");
    return 0;
}
