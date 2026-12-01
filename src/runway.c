#include "runway.h"
#include <math.h>

Runway runway_init(void)
{
    return (Runway){.car.on_wheels = true, .tuning = flight_defaults};
}

void runway_tick(Runway *world, Controls pad)
{
    CarState *car = &world->car;
    FlightEffect assist = flight_step(&world->flight, car, pad, world->tuning);
    Vec3 acceleration = assist.acceleration;
    acceleration.z -= FLIGHT_GRAVITY;

    if (car->on_wheels) {
        Vec3 forward = {sinf(car->heading), cosf(car->heading), 0.0f};
        Vec3 right = {forward.y, -forward.x, 0.0f};
        float along = vec_dot(car->velocity, forward);
        float side = vec_dot(car->velocity, right);
        float drive = 7.5f * pad.throttle * (1.0f - pad.brake) - 0.0029f * along * fabsf(along);
        float coast = 0.45f + 15.0f * pad.brake;
        float next = along + FLIGHT_DT * drive;
        next = copysignf(fmaxf(0.0f, fabsf(next) - FLIGHT_DT * coast), next);
        car->velocity = vec_add(car->velocity, vec_scale(forward, next - along));
        acceleration = vec_add(acceleration, vec_scale(right, -8.0f * side));
        assist.heading_rate = pad.turn * 0.72f * tanhf(along / 8.0f);
        assist.bank_rate = -4.0f * car->bank;
        if (world->flight.phase != ROTATE)
            assist.pitch_rate = -4.0f * car->pitch;
    }

    car->pitch += FLIGHT_DT * assist.pitch_rate;
    car->bank += FLIGHT_DT * assist.bank_rate;
    car->heading = remainderf(car->heading + FLIGHT_DT * assist.heading_rate, 6.2831853f);
    car->velocity = vec_add(car->velocity, vec_scale(acceleration, FLIGHT_DT));
    world->position = vec_add(world->position, vec_scale(car->velocity, FLIGHT_DT));
    bool was_on_wheels = car->on_wheels;
    car->on_wheels = world->position.z <= 0.0f && car->velocity.z <= 0.0f;
    if (car->on_wheels) {
        world->position.z = 0.0f;
        car->velocity.z = 0.0f;
        if (!was_on_wheels && world->flight.enabled)
            world->flight.phase = GROUND;
    }
}
