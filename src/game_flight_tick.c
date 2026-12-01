#include "game_flight_tick.h"
#include "fmath.h"
#include <string.h>

static void reset_vehicle_tracking(GameFlightState *st)
{
    st->tracked_veh_ptr = 0;
    st->tracked_veh_handle = 0;
    st->has_prev_pos = false;
    st->has_cmd_vel = false;
    st->air_frames = 0;
    st->ground_settle_frames = 0;
    st->car.velocity = (Vec3){0.0f, 0.0f, 0.0f};
    st->car.heading = 0.0f;
    st->car.pitch = 0.0f;
    st->car.bank = 0.0f;
    st->car.on_wheels = true;
    st->flight.phase = st->flight.enabled ? GROUND : OFF;
    st->forward_mps = 0.0f;
    st->vertical_mps = 0.0f;
}

void game_flight_init(GameFlightState *st)
{
    memset(st, 0, sizeof(*st));
    st->offline_ok = true;
    st->soft_landing = true;
    st->npc_float = false;
    st->tuning = flight_defaults;
    st->car.on_wheels = true;
}

static void tick_npc_floaters(GameFlightState *st,
                              const GameVehicleSnapshot *veh,
                              const GameNpcVehicle *nearby,
                              int count,
                              float player_speed,
                              float dt,
                              GameFlightCommand *cmd)
{
    if (!st->npc_float || !nearby || count <= 0) {
        st->npc_floating_count = 0;
        return;
    }

    if (veh && veh->valid && player_speed > 4.5f) {
        for (int i = 0; i < count; ++i) {
            if (nearby[i].dist_sq > 5.5f * 5.5f)
                continue;
            int slot = -1, empty = -1;
            for (int k = 0; k < FLIGHT_MAX_NPC_CMDS; ++k) {
                if (st->npc_floaters[k].ticks_left > 0 &&
                    st->npc_floaters[k].handle == nearby[i].handle) {
                    slot = k;
                    break;
                }
                if (empty < 0 && st->npc_floaters[k].ticks_left == 0)
                    empty = k;
            }
            if (slot < 0)
                slot = (empty >= 0) ? empty : 0;
            GameNpcFloater *f = &st->npc_floaters[slot];
            f->handle = nearby[i].handle;
            f->ticks_left = 600u;
            float dx = nearby[i].x - veh->x;
            float dy = nearby[i].y - veh->y;
            float d = fm_sqrtf(dx * dx + dy * dy);
            float inv = (d > 0.25f) ? (1.0f / d) : 0.0f;
            f->vx = st->car.velocity.x * 0.45f + dx * inv * 4.0f;
            f->vy = st->car.velocity.y * 0.45f + dy * inv * 4.0f;
            f->vz = 2.8f;
        }
    }

    uint32_t out_n = 0;
    for (int k = 0; k < FLIGHT_MAX_NPC_CMDS; ++k) {
        GameNpcFloater *f = &st->npc_floaters[k];
        if (f->ticks_left == 0)
            continue;
        f->ticks_left--;
        int found = -1;
        for (int i = 0; i < count; ++i) {
            if (nearby[i].handle == f->handle) {
                found = i;
                break;
            }
        }
        if (found < 0) {
            f->ticks_left = 0;
            continue;
        }
        float target_vz = (f->ticks_left > 420u) ? 1.8f : 0.45f;
        float blend = fm_clampf(dt * 3.0f, 0.0f, 0.25f);
        f->vz += (target_vz - f->vz) * blend;
        f->vx *= (1.0f - 0.15f * dt);
        f->vy *= (1.0f - 0.15f * dt);
        cmd->npcs[out_n].ptr = nearby[found].ptr;
        cmd->npcs[out_n].handle = nearby[found].handle;
        cmd->npcs[out_n].vx = f->vx;
        cmd->npcs[out_n].vy = f->vy;
        cmd->npcs[out_n].vz = f->vz;
        out_n++;
    }
    if (out_n > 0) {
        cmd->npc_count = out_n;
        cmd->apply_flags |= CAVE_APPLY_NPCS;
    }
    st->npc_floating_count = out_n;
}

GameFlightCommand game_flight_tick(GameFlightState *st,
                                   const CavePadSample *pad,
                                   bool in_gameplay,
                                   const GameVehicleSnapshot *veh,
                                   const GameNpcVehicle *nearby_npcs,
                                   int nearby_count,
                                   float dt,
                                   uint64_t now_us)
{
    GameFlightCommand cmd;
    memset(&cmd, 0, sizeof(cmd));
    if (!st || !pad)
        return cmd;

    if (dt < 0.004f) dt = 0.004f;
    if (dt > 0.05f)  dt = 0.05f;

    // Process controller chords (L1 + R1 + D-Pad).
    uint32_t buttons = pad->connected ? pad->buttons : 0u;
    uint32_t prev = st->prev_buttons;
    st->prev_buttons = buttons;

    uint32_t shoulders = GAME_PAD_L1 | GAME_PAD_R1;
    bool pair = (buttons & shoulders) == shoulders;
    bool prev_pair = (prev & shoulders) == shoulders;

    bool up_now    = pair && ((buttons & GAME_PAD_UP) != 0);
    bool down_now  = pair && ((buttons & GAME_PAD_DOWN) != 0);
    bool left_now  = pair && ((buttons & GAME_PAD_LEFT) != 0);
    bool right_now = pair && ((buttons & GAME_PAD_RIGHT) != 0);

    bool up_edge    = up_now    && !(prev_pair && ((prev & GAME_PAD_UP) != 0));
    bool down_edge  = down_now  && !(prev_pair && ((prev & GAME_PAD_DOWN) != 0));
    bool left_edge  = left_now  && !(prev_pair && ((prev & GAME_PAD_LEFT) != 0));
    bool right_edge = right_now && !(prev_pair && ((prev & GAME_PAD_RIGHT) != 0));

    if (up_edge && !down_now && !left_now && !right_now) {
        st->flight.enabled = !st->flight.enabled;
        if (!st->flight.enabled) {
            st->flight.phase = OFF;
            st->has_cmd_vel = false;
        }
        st->toggle_seq++;
        st->block_until_release |= GAME_PAD_UP;
    }
    if (down_edge && !up_now) {
        st->http_toggle_seq++;
        st->block_until_release |= GAME_PAD_DOWN;
    }
    if (left_edge && !up_now && !down_now) {
        st->soft_landing = !st->soft_landing;
        st->soft_landing_seq++;
        st->block_until_release |= GAME_PAD_LEFT;
    }
    if (right_edge && !up_now && !down_now) {
        st->npc_float = !st->npc_float;
        st->npc_float_seq++;
        st->block_until_release |= GAME_PAD_RIGHT;
    }

    if (st->block_until_release) {
        uint32_t still_held = st->block_until_release & buttons;
        st->block_until_release = still_held;
        cmd.pad_block_mask = still_held;
    }

    st->in_gameplay = in_gameplay;
    bool has_veh = (veh != NULL) && veh->valid;
    st->in_vehicle = has_veh;

    // Guard: active gameplay + valid player vehicle.
    if (!st->offline_ok || !in_gameplay || !has_veh) {
        reset_vehicle_tracking(st);
        st->veh_handle = 0;
        st->npc_floating_count = 0;
        return cmd;
    }

    // Reset state cleanly whenever the player enters a different vehicle.
    if (st->tracked_veh_ptr != veh->ptr || st->tracked_veh_handle != veh->handle) {
        reset_vehicle_tracking(st);
        st->tracked_veh_ptr = veh->ptr;
        st->tracked_veh_handle = veh->handle;
        st->takeoff_z = veh->z;
    }
    st->veh_handle = veh->handle;
    cmd.veh_ptr = veh->ptr;
    cmd.veh_handle = veh->handle;

    // Extract current orientation angles from GTA VI's 3x3 vehicle matrix.
    float cur_heading = st->car.heading;
    float cur_pitch = st->car.pitch;
    float cur_bank = st->car.bank;
    flight_angles_from_basis(veh->basis, st->car.heading, &cur_heading, &cur_pitch, &cur_bank);
    st->car.heading = cur_heading;
    st->car.pitch = cur_pitch;
    st->car.bank = cur_bank;

    // Measure world velocity from finite difference of sector-offset world position.
    Vec3 raw_vel = st->car.velocity;
    bool valid_vel = false;
    if (st->has_prev_pos) {
        float vx = (veh->x - st->prev_x) / dt;
        float vy = (veh->y - st->prev_y) / dt;
        float vz = (veh->z - st->prev_z) / dt;
        float spd_sq = vx * vx + vy * vy + vz * vz;
        if (spd_sq < 220.0f * 220.0f) {
            raw_vel = (Vec3){vx, vy, vz};
            valid_vel = true;
        } else {
            st->has_cmd_vel = false;
            st->car.on_wheels = true;
            st->air_frames = 0;
            st->takeoff_z = veh->z;
        }
    }
    st->prev_x = veh->x;
    st->prev_y = veh->y;
    st->prev_z = veh->z;
    st->has_prev_pos = true;
    st->position = (Vec3){veh->x, veh->y, veh->z};

    if (valid_vel) {
        if (st->car.on_wheels) {
            st->car.velocity.x = st->car.velocity.x * 0.45f + raw_vel.x * 0.55f;
            st->car.velocity.y = st->car.velocity.y * 0.45f + raw_vel.y * 0.55f;
            st->car.velocity.z = st->car.velocity.z * 0.45f + raw_vel.z * 0.55f;
        } else {
            st->car.velocity = raw_vel;
        }
    }

    Controls ctrl = flight_pad(pad->lx, pad->ly, pad->l2, pad->r2, false);
    Tuning tuning = flight_tuning_valid(st->tuning) ? st->tuning : flight_defaults;

    Basis axes = flight_basis(&st->car);
    float fwd_speed = fm_fmaxf(0.0f, vec_dot(st->car.velocity, axes.forward));

    // Touchdown & takeoff detection.
    if (!st->car.on_wheels && valid_vel) {
        bool ground_arrest = st->has_cmd_vel && st->cmd_vz < -0.6f &&
                             ctrl.pitch < 0.15f &&
                             raw_vel.z > st->cmd_vz + 1.8f &&
                             raw_vel.z > -1.2f;
        bool flat_settle = fm_fabsf(raw_vel.z) < 0.35f &&
                           ctrl.pitch < 0.15f &&
                           fm_fabsf(cur_pitch) < 0.38f &&
                           fm_fabsf(cur_bank) < 0.45f;
        if (flat_settle)
            st->ground_settle_frames++;
        else
            st->ground_settle_frames = 0;

        if (ground_arrest || st->ground_settle_frames >= 10u) {
            st->car.on_wheels = true;
            st->has_cmd_vel = false;
            st->air_frames = 0;
            st->ground_settle_frames = 0;
            st->takeoff_z = veh->z;

            if (st->soft_landing) {
                CarState level_car = st->car;
                level_car.pitch *= 0.25f;
                level_car.bank *= 0.25f;
                flight_basis_to_matrix(flight_basis(&level_car), cmd.xform);
                cmd.z_nudge = 0.0f;
                cmd.vel[0] = raw_vel.x;
                cmd.vel[1] = raw_vel.y;
                cmd.vel[2] = fm_clampf(raw_vel.z, -1.0f, 0.4f);
                cmd.apply_flags |= CAVE_APPLY_XFORM | CAVE_APPLY_VEL | CAVE_APPLY_REPAIR;
                st->last_repair_us = now_us;
            }
        }
    } else if (st->car.on_wheels && valid_vel) {
        if (st->flight.enabled && st->flight.phase == ROTATE) {
            if (raw_vel.z > 1.2f || veh->z > st->takeoff_z + 0.35f) {
                st->air_frames++;
                if (st->air_frames >= 3u || veh->z > st->takeoff_z + 0.45f) {
                    st->car.on_wheels = false;
                    st->ground_settle_frames = 0;
                }
            } else {
                st->air_frames = 0;
            }
        } else if (st->flight.enabled && raw_vel.z < -3.5f && fwd_speed > 12.0f) {
            st->air_frames++;
            if (st->air_frames >= 4u) {
                st->car.on_wheels = false;
                st->ground_settle_frames = 0;
            }
        } else {
            st->air_frames = 0;
            st->takeoff_z = veh->z;
        }
    }

    FlightEffect eff = flight_step(&st->flight, &st->car, ctrl, tuning);
    st->flight_ticks++;

    if (st->flight.enabled && st->flight.phase != OFF && st->flight.phase != GROUND && valid_vel) {
        float new_heading = fm_wrap_pi(st->car.heading + eff.heading_rate * dt);
        float new_pitch = fm_clampf(st->car.pitch + eff.pitch_rate * dt, -1.10f, 1.10f);
        float new_bank = fm_clampf(st->car.bank + eff.bank_rate * dt, -1.20f, 1.20f);
        if (st->car.on_wheels) {
            new_pitch = fm_clampf(new_pitch, -0.25f, 0.48f);
            new_bank = st->car.bank * 0.85f;
        }

        Vec3 new_vel = vec_add(st->car.velocity, vec_scale(eff.acceleration, dt));
        float z_nudge = 0.0f;
        if (st->car.on_wheels && new_pitch > 0.05f && eff.acceleration.z > 1.0f) {
            if (new_vel.z < 1.6f)
                new_vel.z += 2.4f * dt;
            z_nudge = 0.025f;
        }

        float speed_len = fm_sqrtf(vec_dot(new_vel, new_vel));
        if (speed_len > 115.0f)
            new_vel = vec_scale(new_vel, 115.0f / speed_len);

        CarState next_car = st->car;
        next_car.heading = new_heading;
        next_car.pitch = new_pitch;
        next_car.bank = new_bank;

        flight_basis_to_matrix(flight_basis(&next_car), cmd.xform);
        cmd.z_nudge = z_nudge;
        cmd.vel[0] = new_vel.x;
        cmd.vel[1] = new_vel.y;
        cmd.vel[2] = new_vel.z;
        cmd.apply_flags |= CAVE_APPLY_XFORM | CAVE_APPLY_VEL;

        if (st->soft_landing && !st->car.on_wheels && new_vel.z < -8.0f &&
            (now_us >= st->last_repair_us + 500000u || now_us < st->last_repair_us)) {
            cmd.apply_flags |= CAVE_APPLY_REPAIR;
            st->last_repair_us = now_us;
        }

        st->car.heading = new_heading;
        st->car.pitch = new_pitch;
        st->car.bank = new_bank;
        st->car.velocity = new_vel;
        st->cmd_vx = new_vel.x;
        st->cmd_vy = new_vel.y;
        st->cmd_vz = new_vel.z;
        st->has_cmd_vel = true;
    } else {
        st->has_cmd_vel = false;
    }

    tick_npc_floaters(st, veh, nearby_npcs, nearby_count, fwd_speed, dt, &cmd);

    Basis final_axes = flight_basis(&st->car);
    st->forward_mps = vec_dot(st->car.velocity, final_axes.forward);
    st->vertical_mps = st->car.velocity.z;
    return cmd;
}
