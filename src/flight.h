#ifndef FLIGHT_H
#define FLIGHT_H

#include <stdbool.h>
#include <stdint.h>

enum { FLIGHT_HZ = 60 };
#define FLIGHT_DT (1.0f / FLIGHT_HZ)
#define FLIGHT_GRAVITY 9.81f
#define FLIGHT_TAKEOFF_SPEED 22.0f

typedef struct { float x, y, z; } Vec3;
typedef struct { Vec3 forward, right, up; } Basis;

// Metres and seconds. Zero heading faces +Y; +X is right, +Z is up.
// Positive angles (radians) turn right, pitch nose up and bank right.
typedef struct {
    Vec3 velocity;
    float heading, pitch, bank;
    bool on_wheels;
} CarState;

typedef struct {
    float throttle, brake;  // [0, 1]
    float pitch, turn;      // [-1, 1], pull back and steer right are positive
    bool toggle_chord;      // sampled button level
} Controls;

typedef struct { float lift, thrust, drag; } Tuning; // multipliers
extern const Tuning flight_defaults;
bool flight_tuning_valid(Tuning t);

typedef enum { OFF, GROUND, ROTATE, FLYING, GLIDE, STALL } FlightPhase;
typedef struct {
    FlightPhase phase;
    bool enabled, chord_held;
} Flight;

// Add these accelerations (m/s²) and angle rates (rad/s) for one tick.
// The caller owns gravity, tyres, ground handling, contact and integration.
typedef struct {
    Vec3 acceleration;
    float heading_rate, pitch_rate, bank_rate;
} FlightEffect;

Basis flight_basis(const CarState *car);
void flight_angles_from_basis(Basis b, float fallback_heading,
                              float *heading, float *pitch, float *bank);
void flight_basis_to_matrix(Basis b, float out_m[12]);
Controls flight_pad(uint8_t lx, uint8_t ly, uint8_t l2, uint8_t r2, bool chord);
FlightEffect flight_step(Flight *flight, const CarState *car, Controls pad, Tuning tuning);
const char *flight_phase_name(FlightPhase phase);

static inline Vec3 vec_add(Vec3 a, Vec3 b)
{
    return (Vec3){a.x + b.x, a.y + b.y, a.z + b.z};
}

static inline Vec3 vec_scale(Vec3 a, float s)
{
    return (Vec3){a.x * s, a.y * s, a.z * s};
}

static inline float vec_dot(Vec3 a, Vec3 b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

#endif
