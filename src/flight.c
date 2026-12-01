#include "flight.h"

#ifdef FLIGHT_FREESTANDING
#include "fmath.h"
#define F_FABSF(x)       fm_fabsf(x)
#define F_FMINF(a, b)    fm_fminf((a), (b))
#define F_FMAXF(a, b)    fm_fmaxf((a), (b))
#define F_COPYSIGNF(a,b) fm_copysignf((a), (b))
#define F_SQRTF(x)       fm_sqrtf(x)
#define F_SINF(x)        fm_sinf(x)
#define F_COSF(x)        fm_cosf(x)
#define F_TANF(x)        fm_tanf(x)
#define F_ASINF(x)       fm_asinf(x)
#define F_ATAN2F(y, x)   fm_atan2f((y), (x))
#else
#include <math.h>
#define F_FABSF(x)       fabsf(x)
#define F_FMINF(a, b)    fminf((a), (b))
#define F_FMAXF(a, b)    fmaxf((a), (b))
#define F_COPYSIGNF(a,b) copysignf((a), (b))
#define F_SQRTF(x)       sqrtf(x)
#define F_SINF(x)        sinf(x)
#define F_COSF(x)        cosf(x)
#define F_TANF(x)        tanf(x)
#define F_ASINF(x)       asinf(x)
#define F_ATAN2F(y, x)   atan2f((y), (x))
#endif

const Tuning flight_defaults = {1.0f, 1.0f, 1.0f};

bool flight_tuning_valid(Tuning t)
{
    return t.lift >= 0.25f && t.lift <= 2.0f &&
           t.thrust >= 0.25f && t.thrust <= 2.0f &&
           t.drag >= 0.25f && t.drag <= 2.0f;
}

static float clamp(float value, float low, float high)
{
    return F_FMINF(high, F_FMAXF(low, value));
}

static float stick(uint8_t raw)
{
    float value = ((float)raw - 127.5f) / 127.5f;
    float magnitude = F_FMAXF(0.0f, (F_FABSF(value) - 0.09f) / 0.91f);
    return F_COPYSIGNF(magnitude, value);
}

Controls flight_pad(uint8_t lx, uint8_t ly, uint8_t l2, uint8_t r2, bool chord)
{
    return (Controls){
        .pitch = stick(ly), .turn = stick(lx), .brake = l2 / 255.0f,
        .throttle = r2 / 255.0f, .toggle_chord = chord
    };
}

Basis flight_basis(const CarState *car)
{
    float sh = F_SINF(car->heading), ch = F_COSF(car->heading);
    float sp = F_SINF(car->pitch), cp = F_COSF(car->pitch);
    float sb = F_SINF(car->bank), cb = F_COSF(car->bank);
    Vec3 right = {ch, -sh, 0.0f};
    Vec3 up = {-sh * sp, -ch * sp, cp};
    return (Basis){
        .forward = {sh * cp, ch * cp, sp},
        .right = vec_add(vec_scale(right, cb), vec_scale(up, -sb)),
        .up = vec_add(vec_scale(right, sb), vec_scale(up, cb))
    };
}

void flight_angles_from_basis(Basis b, float fallback_heading,
                              float *heading, float *pitch, float *bank)
{
    float p = F_ASINF(clamp(b.forward.z, -1.0f, 1.0f));
    float h = fallback_heading;
    float horiz = F_SQRTF(b.forward.x * b.forward.x + b.forward.y * b.forward.y);
    if (horiz > 0.01f)
        h = F_ATAN2F(b.forward.x, b.forward.y);
    float sh = F_SINF(h), ch = F_COSF(h);
    float sp = F_SINF(p), cp = F_COSF(p);
    Vec3 r0 = {ch, -sh, 0.0f};
    Vec3 u0 = {-sh * sp, -ch * sp, cp};
    float bk = F_ATAN2F(vec_dot(b.up, r0), vec_dot(b.up, u0));
    if (heading) *heading = h;
    if (pitch) *pitch = p;
    if (bank) *bank = bk;
}

void flight_basis_to_matrix(Basis b, float out_m[12])
{
    out_m[0] = b.right.x;   out_m[1] = b.right.y;   out_m[2] = b.right.z;   out_m[3] = 0.0f;
    out_m[4] = b.forward.x; out_m[5] = b.forward.y; out_m[6] = b.forward.z; out_m[7] = 0.0f;
    out_m[8] = b.up.x;      out_m[9] = b.up.y;      out_m[10] = b.up.z;     out_m[11] = 0.0f;
}

#ifndef FLIGHT_FREESTANDING
const char *flight_phase_name(FlightPhase phase)
{
    static const char *const names[] = {"off", "ground", "rotate", "flying", "glide", "stall"};
    return (unsigned)phase <= STALL ? names[phase] : "unknown";
}
#endif

FlightEffect flight_step(Flight *flight, const CarState *car, Controls pad, Tuning tuning)
{
    FlightEffect effect = {0};
    if (pad.toggle_chord && !flight->chord_held)
        flight->enabled = !flight->enabled;
    flight->chord_held = pad.toggle_chord;
    if (!flight->enabled) {
        flight->phase = OFF;
        return effect;
    }

    Basis axes = flight_basis(car);
    float speed = F_FMAXF(0.0f, vec_dot(car->velocity, axes.forward));
    if (car->on_wheels) {
        // A little hysteresis keeps pitching up from cancelling its own rotation.
        float threshold = FLIGHT_TAKEOFF_SPEED - (flight->phase == ROTATE ? 2.0f : 0.0f);
        if (speed < threshold || pad.pitch < 0.12f) {
            flight->phase = GROUND;
            return effect;
        }
        flight->phase = ROTATE;
    } else if (speed < (flight->phase == STALL ? 15.0f : 12.0f)) {
        flight->phase = STALL;
    } else {
        flight->phase = pad.throttle < 0.05f && F_FABSF(pad.pitch) < 0.08f ? GLIDE : FLYING;
    }

    // Stall is continuous. The phase thresholds above only label it.
    float authority = clamp((speed - 4.0f) / 15.0f, 0.0f, 1.0f);
    authority = authority * authority * (3.0f - 2.0f * authority);
    float target_pitch = 0.44f * pad.pitch * authority - 0.18f * (1.0f - authority);
    effect.pitch_rate = clamp(2.2f * (target_pitch - car->pitch), -0.72f, 0.72f);
    if (!car->on_wheels) {
        float target_bank = 0.82f * pad.turn * authority;
        effect.bank_rate = clamp(2.4f * (target_bank - car->bank), -1.15f, 1.15f);
        effect.heading_rate = FLIGHT_GRAVITY * F_TANF(clamp(car->bank, -0.95f, 0.95f))
                              * authority / F_FMAXF(speed, 12.0f);
    }

    Vec3 v = car->velocity;
    float length = F_SQRTF(vec_dot(v, v));
    float drag = tuning.drag * (0.014f + 0.0018f * length) + 0.55f * pad.brake;
    effect.acceleration = vec_scale(v, -drag);
    if (!car->on_wheels) {
        float thrust = tuning.thrust * 9.0f * pad.throttle * (1.0f - pad.brake);
        effect.acceleration = vec_add(effect.acceleration, vec_scale(axes.forward, thrust));
        float slip = vec_dot(v, axes.right);
        effect.acceleration = vec_add(effect.acceleration, vec_scale(axes.right, -0.85f * slip));
    }
    if (speed > 0.0f && length > 0.001f) {
        // Wing lift bends the velocity vector without adding kinetic energy.
        Vec3 travel = vec_scale(v, 1.0f / length);
        Vec3 normal = vec_add(axes.up, vec_scale(travel, -vec_dot(axes.up, travel)));
        float normal_length = F_SQRTF(vec_dot(normal, normal));
        float attack = F_ATAN2F(-vec_dot(v, axes.up), speed);
        float trim = F_FMINF(0.35f * speed, 0.85f * FLIGHT_GRAVITY);
        float lift = trim + 1.55f * speed * clamp(attack, -0.4f, 0.45f);
        lift = clamp(tuning.lift * lift * authority, 0.0f, 2.8f * FLIGHT_GRAVITY);
        if (normal_length > 0.001f)
            effect.acceleration = vec_add(effect.acceleration, vec_scale(normal, lift / normal_length));
    }
    return effect;
}
