#ifndef GAME_FLIGHT_TICK_H
#define GAME_FLIGHT_TICK_H

#include "cave_ipc.h"
#include "flight.h"
#include <stdbool.h>
#include <stdint.h>

// PS5 DualSense button masks (matching ScePadData.buttons).
#define GAME_PAD_L3    UINT32_C(0x00000002)
#define GAME_PAD_UP    UINT32_C(0x00000010)
#define GAME_PAD_RIGHT UINT32_C(0x00000020)
#define GAME_PAD_DOWN  UINT32_C(0x00000040)
#define GAME_PAD_LEFT  UINT32_C(0x00000080)
#define GAME_PAD_L1    UINT32_C(0x00000400)
#define GAME_PAD_R1    UINT32_C(0x00000800)
#define GAME_PAD_CROSS UINT32_C(0x00004000)

typedef struct {
    uint64_t ptr;
    uint32_t handle;
    float x, y, z;
    Basis basis;
    bool valid;
} GameVehicleSnapshot;

typedef struct {
    uint64_t ptr;
    uint32_t handle;
    float x, y, z;
    float dist_sq;
} GameNpcVehicle;

typedef struct {
    uint32_t handle;
    uint32_t ticks_left;
    float vx, vy, vz;
} GameNpcFloater;

typedef struct {
    Flight flight;
    CarState car;
    Tuning tuning;
    Vec3 position;

    bool offline_ok;
    bool async_pipeline;
    bool soft_landing;
    bool npc_float;
    bool cruise_active;
    bool in_gameplay;
    bool in_vehicle;

    uint32_t veh_handle;
    uint64_t tracked_veh_ptr;
    uint32_t tracked_veh_handle;
    uint32_t prev_buttons;
    uint32_t block_until_release;

    uint32_t toggle_seq;
    uint32_t soft_landing_seq;
    uint32_t npc_float_seq;
    uint32_t http_toggle_seq;
    uint32_t cruise_seq;
    uint32_t npc_floating_count;
    uint64_t flight_ticks;
    uint64_t last_repair_us;
    uint64_t repair_until_us;

    float cruise_speed_mps;
    float cruise_alt_m;

    bool has_prev_pos;
    float prev_x, prev_y, prev_z;
    float stationary_time;
    bool physics_paused;
    bool settling_from_descent;
    bool has_cmd_vel;
    float cmd_vx, cmd_vy, cmd_vz;
    bool has_prev_cmd_vel;
    float prev_cmd_vx, prev_cmd_vy, prev_cmd_vz;
    float prev_z_nudge;
    uint32_t air_frames;
    uint32_t liftoff_grace_frames;
    uint32_t ground_settle_frames;
    float takeoff_z;
    float forward_mps;
    float vertical_mps;

    GameNpcFloater npc_floaters[FLIGHT_MAX_NPC_CMDS];
} GameFlightState;

typedef struct {
    uint32_t pad_block_mask;
    uint32_t apply_flags;
    uint64_t veh_ptr;
    uint32_t veh_handle;
    float xform[12];
    float z_nudge;
    float vel[3];
    uint32_t npc_count;
    CaveNpcVelCmd npcs[FLIGHT_MAX_NPC_CMDS];
} GameFlightCommand;

void game_flight_init(GameFlightState *st);

// Pure deterministic per-frame controller + RIPAZHA aerodynamics + soft landing + NPC float.
GameFlightCommand game_flight_tick(GameFlightState *st,
                                   const CavePadSample *pad,
                                   bool in_gameplay,
                                   const GameVehicleSnapshot *veh,
                                   const GameNpcVehicle *nearby_npcs,
                                   int nearby_count,
                                   float dt,
                                   uint64_t now_us);

#endif
