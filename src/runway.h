#ifndef RUNWAY_H
#define RUNWAY_H

#include "flight.h"

// A flat test track with its own vehicle, tyre forces and wheel contact.
typedef struct {
    Flight flight;
    CarState car;
    Vec3 position;
    Tuning tuning;
} Runway;

Runway runway_init(void);
void runway_tick(Runway *world, Controls pad);

#endif
