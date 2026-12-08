#include "runway.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "%s:%d: %s\n", __func__, __LINE__, #expr); exit(1); \
} } while (0)

static bool near(float a, float b)
{
    return fabsf(a - b) < 0.0001f;
}

static void advance(Runway *world, Controls pad, int frames)
{
    for (int frame = 0; frame < frames; ++frame)
        runway_tick(world, pad);
}

static Runway airborne(float speed)
{
    Runway world = runway_init();
    world.flight.enabled = true;
    world.position.z = 200.0f;
    world.car.velocity.y = speed;
    world.car.on_wheels = false;
    return world;
}

static bool zero_assist(FlightEffect e)
{
    return vec_dot(e.acceleration, e.acceleration) == 0.0f &&
           e.heading_rate == 0.0f && e.pitch_rate == 0.0f && e.bank_rate == 0.0f;
}

static void basis_and_pad(void)
{
    for (int i = -5; i <= 5; ++i) {
        CarState car = {.heading = i * 0.75f, .pitch = i * 0.31f, .bank = i * 0.39f};
        Basis b = flight_basis(&car);
        CHECK(near(vec_dot(b.forward, b.forward), 1) && near(vec_dot(b.up, b.up), 1));
        CHECK(near(vec_dot(b.right, b.right), 1) && near(vec_dot(b.up, b.right), 0));
        CHECK(near(vec_dot(b.forward, b.right), 0) && near(vec_dot(b.forward, b.up), 0));
        CHECK(near(b.right.x * b.forward.y - b.right.y * b.forward.x, b.up.z));
    }
    Basis b = flight_basis(&(CarState){.pitch = 0.2f, .bank = 0.3f});
    CHECK(b.forward.z > 0 && b.up.x > 0 && b.right.z < 0);
    Controls p = flight_pad(127, 128, 0, 255, true);
    CHECK(p.pitch == 0 && p.turn == 0 && p.throttle == 1 && p.brake == 0 && p.toggle_chord);
    p = flight_pad(0, 255, 127, 0, false);
    CHECK(near(p.turn, -1) && near(p.pitch, 1) && fabsf(p.brake - 0.5f) < 0.003f);
    float previous = -1;
    for (int i = 0; i < 256; ++i) {
        p = flight_pad((uint8_t)i, (uint8_t)i, 255, 0, false);
        CHECK(p.pitch >= previous && p.pitch <= 1 && p.turn == p.pitch && p.brake == 1);
        previous = p.pitch;
    }
}

static void toggle_and_ground_handling(void)
{
    Runway armed = runway_init(), stock = runway_init();
    CHECK(!armed.flight.enabled);
    for (int i = 0; i < 6 * FLIGHT_HZ; ++i) {
        Controls p = {.throttle = 1, .turn = 0.15f, .pitch = i < 2 * FLIGHT_HZ ? 1 : 0};
        runway_tick(&stock, p);
        p.toggle_chord = i < FLIGHT_HZ;
        runway_tick(&armed, p);
        CHECK(armed.flight.enabled && armed.flight.phase == GROUND);
        CHECK(armed.car.on_wheels && armed.position.z == 0 && armed.car.pitch == 0);
        CHECK(armed.position.x == stock.position.x && armed.position.y == stock.position.y);
        CHECK(armed.car.heading == stock.car.heading);
    }
    CHECK(vec_dot(armed.car.velocity, flight_basis(&armed.car).forward) > FLIGHT_TAKEOFF_SPEED);
    advance(&armed, (Controls){.toggle_chord = true, .pitch = 1}, FLIGHT_HZ);
    CHECK(!armed.flight.enabled && armed.flight.phase == OFF && armed.car.on_wheels);
}

static void takeoff_gate(void)
{
    CarState car = {.on_wheels = true};
    Flight flight = {.enabled = true};
    Controls pull = {.pitch = 1.0f};
    const Vec3 no_rotation[] = {{0, 0, 0}, {0, -40, 0}, {50, 0, 0}, {0, 0, 40}, {0, FLIGHT_TAKEOFF_SPEED - 0.01f, 0}};
    for (unsigned i = 0; i < sizeof(no_rotation) / sizeof(no_rotation[0]); ++i) {
        car.velocity = no_rotation[i];
        CHECK(zero_assist(flight_step(&flight, &car, pull, flight_defaults)));
    }
    car.velocity.y = FLIGHT_TAKEOFF_SPEED;
    CHECK(zero_assist(flight_step(&flight, &car, (Controls){.throttle = 1}, flight_defaults)));
    FlightEffect e = flight_step(&flight, &car, pull, flight_defaults);
    CHECK(flight.phase == ROTATE && e.pitch_rate > 0 && e.bank_rate == 0);
    CHECK(e.acceleration.z < FLIGHT_GRAVITY); // nose still level, wheels carry the car
    car.velocity.y -= 1;
    flight_step(&flight, &car, pull, flight_defaults);
    CHECK(flight.phase == ROTATE);
    car.velocity.y -= 2;
    CHECK(zero_assist(flight_step(&flight, &car, pull, flight_defaults)) && flight.phase == GROUND);
}

static void aerodynamic_forces(void)
{
    Runway w = airborne(28);
    FlightEffect level = flight_step(&w.flight, &w.car, (Controls){0}, w.tuning);
    w.car.pitch = 0.15f;
    FlightEffect climb = flight_step(&w.flight, &w.car, (Controls){0}, w.tuning);
    w.car.velocity.y = 38;
    FlightEffect fast = flight_step(&w.flight, &w.car, (Controls){0}, w.tuning);
    CHECK(level.acceleration.z < FLIGHT_GRAVITY && climb.acceleration.z > FLIGHT_GRAVITY);
    CHECK(fast.acceleration.z > climb.acceleration.z && climb.acceleration.z > level.acceleration.z);
    w.car.velocity = (Vec3){2, 32, 3};
    w.car.bank = 0.3f;
    FlightEffect a = flight_step(&w.flight, &w.car, (Controls){0}, w.tuning);
    w.tuning.lift = 1.25f;
    FlightEffect b = flight_step(&w.flight, &w.car, (Controls){0}, w.tuning);
    Vec3 lift_change = vec_add(b.acceleration, vec_scale(a.acceleration, -1));
    CHECK(lift_change.z > 0 && fabsf(vec_dot(lift_change, w.car.velocity)) < 0.001f);
    CHECK(flight_tuning_valid((Tuning){0.25f, 2, 1}));
    CHECK(!flight_tuning_valid((Tuning){NAN, 1, 1}) && !flight_tuning_valid((Tuning){1, INFINITY, 1}));
    CHECK(!flight_tuning_valid((Tuning){1, 1, -1}));
}

static void bank_and_level(void)
{
    Runway right = airborne(30), left = right;
    Controls pad = {.throttle = 0.5f, .pitch = 0.25f, .turn = 0.8f};
    runway_tick(&right, pad);
    CHECK(right.car.bank > 0 && right.car.bank < 0.06f && right.car.heading > 0);
    advance(&right, pad, FLIGHT_HZ - 1);
    pad.turn = -pad.turn;
    advance(&left, pad, FLIGHT_HZ);
    CHECK(right.car.bank > 0.42f && right.car.heading > 0.70f && right.car.velocity.x > 10);
    CHECK(near(right.car.heading, -left.car.heading) && near(right.position.x, -left.position.x));
    CHECK(near(right.position.y, left.position.y) && near(right.position.z, left.position.z));
    float first_bank = right.car.bank;
    runway_tick(&right, (Controls){0});
    CHECK(right.car.bank < first_bank && right.car.bank > first_bank - 0.06f);
    advance(&right, (Controls){0}, 3 * FLIGHT_HZ);
    CHECK(fabsf(right.car.bank) < 0.001f && fabsf(right.car.pitch) < 0.001f);
    CHECK(right.flight.phase == GLIDE && right.car.velocity.z < 0);
}

static void brake_stall_and_recovery(void)
{
    Runway brake = airborne(28), powered = brake, glide = brake;
    for (int i = 0; i < 2 * FLIGHT_HZ; ++i) {
        float previous = brake.car.velocity.y;
        runway_tick(&brake, (Controls){.brake = 1});
        CHECK(brake.car.velocity.y > 0 && fabsf(previous - brake.car.velocity.y) < 0.5f);
        runway_tick(&powered, (Controls){.throttle = 1});
        runway_tick(&glide, (Controls){0});
    }
    CHECK(powered.car.velocity.y > glide.car.velocity.y && glide.car.velocity.y > brake.car.velocity.y);
    CHECK(brake.flight.phase == STALL && brake.car.velocity.z < -1 && brake.car.pitch < 0);
    advance(&brake, (Controls){.throttle = 1}, 4 * FLIGHT_HZ);
    CHECK(brake.flight.phase == FLYING && brake.car.velocity.y > 20 && !brake.car.on_wheels);
    Runway slow = airborne(0);
    float height = slow.position.z;
    advance(&slow, (Controls){.pitch = 1, .throttle = 1}, FLIGHT_HZ);
    CHECK(slow.position.z < height - 3 && slow.flight.phase == STALL);
    slow.car.pitch = 0;
    slow.car.velocity = (Vec3){0, 11, 0};
    flight_step(&slow.flight, &slow.car, (Controls){0}, slow.tuning);
    CHECK(slow.flight.phase == STALL);
    slow.car.velocity.y = 13;
    flight_step(&slow.flight, &slow.car, (Controls){0}, slow.tuning);
    CHECK(slow.flight.phase == GLIDE);
}

static void disable_in_flight(void)
{
    Runway w = airborne(35);
    w.car.pitch = 0.2f;
    w.car.velocity.z = 3;
    runway_tick(&w, (Controls){.pitch = 1, .throttle = 1, .toggle_chord = true});
    CHECK(w.flight.phase == OFF && !w.flight.enabled);
    CHECK(near(w.car.velocity.z, 3 - FLIGHT_DT * FLIGHT_GRAVITY));
    CHECK(w.car.velocity.y == 35 && w.car.pitch == 0.2f && w.position.z > 200);
    advance(&w, (Controls){.toggle_chord = true}, 20);
    CHECK(!w.flight.enabled);
    runway_tick(&w, (Controls){0});
    runway_tick(&w, (Controls){.toggle_chord = true});
    CHECK(w.flight.enabled && w.flight.phase == GLIDE);
}

static void runway_landing(void)
{
    Runway w = runway_init();
    w.flight.enabled = true;
    advance(&w, (Controls){.throttle = 1}, 5 * FLIGHT_HZ);
    CHECK(w.car.on_wheels && w.car.pitch == 0);
    advance(&w, (Controls){.throttle = 0.85f, .pitch = 0.7f}, 3 * FLIGHT_HZ);
    CHECK(w.position.z > 12 && !w.car.on_wheels && w.car.velocity.z > 4);
    float final_descent = 0;
    for (int i = 0; i < 60 * FLIGHT_HZ && !w.car.on_wheels; ++i) {
        final_descent = w.car.velocity.z;
        runway_tick(&w, (Controls){0});
        CHECK(w.position.z >= 0);
    }
    CHECK(w.car.on_wheels && w.position.z == 0 && w.car.velocity.z == 0);
    CHECK(final_descent < -0.2f && final_descent > -3);
    CHECK(w.car.velocity.y > 12);
    advance(&w, (Controls){.brake = 1}, 3 * FLIGHT_HZ);
    CHECK(w.flight.phase == GROUND && w.position.z == 0 && near(w.car.velocity.y, 0));
}

static void sustained_inputs(void)
{
    // Repeat full control reversals and tuning extremes across many contacts.
    for (int profile = 0; profile < 8; ++profile) {
        Runway w = airborne(35);
        w.tuning = (Tuning){profile & 1 ? 2 : 0.25f, profile & 2 ? 2 : 0.25f, profile & 4 ? 2 : 0.25f};
        for (int i = 0; i < 180 * FLIGHT_HZ; ++i) {
            Controls p = {.throttle = i % 480 < 380, .brake = i % 480 > 400,
                          .pitch = i % 720 < 580 ? 1 : -1, .turn = i % 151 < 75 ? 1 : -1};
            runway_tick(&w, p);
            CHECK(isfinite(w.position.x) && isfinite(w.position.y) && isfinite(w.position.z));
            CHECK(w.position.z >= 0 && fabsf(w.car.pitch) <= 0.50f && fabsf(w.car.bank) <= 0.83f);
            CHECK(vec_dot(w.car.velocity, w.car.velocity) < 250.0f * 250.0f);
        }
    }
}

int main(void)
{
    basis_and_pad();
    toggle_and_ground_handling();
    takeoff_gate();
    aerodynamic_forces();
    bank_and_level();
    brake_stall_and_recovery();
    disable_in_flight();
    runway_landing();
    sustained_inputs();
    puts("PASS: 9 flight test groups, including 86,400 stress ticks.");
    return 0;
}
