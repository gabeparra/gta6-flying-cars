#include "runway.h"
#include <math.h>
#include <stdio.h>

int main(void)
{
    Runway world = runway_init();
    float peak = 0.0f;
    bool took_off = false;
    puts("time(s)  phase     fwd(m/s)  height(m)  climb(m/s)  pitch(deg)  bank(deg)  heading(deg)");
    for (int frame = 0; frame < 90 * FLIGHT_HZ; ++frame) {
        Controls pad = {.toggle_chord = frame == 0};
        if (frame < 5 * FLIGHT_HZ) {
            pad.throttle = 1.0f;
        } else if (frame < 8 * FLIGHT_HZ) {
            pad.throttle = 0.85f;
            pad.pitch = 0.78f;
        } else if (frame < 10 * FLIGHT_HZ) {
            pad.throttle = 0.5f;
            pad.pitch = 0.40f;
            pad.turn = 0.80f;
        }
        FlightPhase previous = world.flight.phase;
        float before_contact = world.car.velocity.z;
        runway_tick(&world, pad);
        peak = fmaxf(peak, world.position.z);
        took_off |= !world.car.on_wheels;
        bool touchdown = took_off && world.car.on_wheels;
        if (frame % FLIGHT_HZ == 0 || world.flight.phase != previous || touchdown) {
            Basis axes = flight_basis(&world.car);
            const float degrees = 57.29578f;
            printf("%7.2f  %-8s  %8.2f  %9.2f  %10.2f  %10.1f  %9.1f  %12.1f\n",
                   (frame + 1) * FLIGHT_DT, touchdown ? "contact" : flight_phase_name(world.flight.phase),
                   vec_dot(world.car.velocity, axes.forward), world.position.z, world.car.velocity.z,
                   degrees * world.car.pitch, degrees * world.car.bank, degrees * world.car.heading);
        }
        if (touchdown) {
            printf("Peak %.2f m. Final approach %.2f m/s vertical.\n", peak, before_contact);
            return 0;
        }
    }
    fputs("Replay ended without a takeoff and landing.\n", stderr);
    return 1;
}
