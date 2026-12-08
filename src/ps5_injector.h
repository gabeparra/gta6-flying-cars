#ifndef PS5_INJECTOR_H
#define PS5_INJECTOR_H

#include "cave_ipc.h"
#include "game_flight_tick.h"
#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>

typedef struct {
    pid_t pid;
    uint64_t eboot_base;
    uint64_t cave_addr;
    uint64_t shared_addr;
    uint64_t orig_pad_read_state;
    uint64_t cr3;
    uint64_t dmap;
    bool attached;
    char last_error[160];
} Ps5GameSession;

// Pure helper: finds an aligned run of zero bytes of length >= need_bytes
// with margin_bytes of leading/trailing zeroes inside buf[0..buf_len).
// Returns offset within buf, or (size_t)-1 if none fits.
size_t ps5_find_zero_gap(const uint8_t *buf, size_t buf_len,
                         size_t need_bytes, size_t align, size_t margin_bytes);

// Returns true for non-car CVehicle subclasses (boats/lanchas, helicopters, planes)
// that should keep stock game physics instead of Flying Cars overrides.
bool ps5_vehicle_vtable_excluded(uint64_t vtbl_rva);

#ifdef __PROSPERO__
void ps5_injector_set_log(void (*log_fn)(const char *fmt, ...));
void ps5_injector_terminate_previous(const char *comm_name);
bool ps5_injector_find_and_attach(Ps5GameSession *sess);
void ps5_injector_detach(Ps5GameSession *sess);
bool ps5_injector_process_alive(const Ps5GameSession *sess);

bool ps5_injector_read_shared(const Ps5GameSession *sess, FlightShared *out);
bool ps5_injector_read_veh_vtable_rva(const Ps5GameSession *sess, uint64_t veh_ptr, uint64_t *out_rva);
bool ps5_injector_read_game_state(const Ps5GameSession *sess, uint32_t *out_flags);
bool ps5_injector_write_command(const Ps5GameSession *sess,
                                const GameFlightCommand *cmd,
                                uint32_t next_cmd_seq);
int ps5_injector_scan_nearby_npcs(const Ps5GameSession *sess,
                                  uint64_t skip_veh_ptr,
                                  float ref_x, float ref_y, float ref_z,
                                  GameNpcVehicle *out, int cap_out,
                                  float max_dist_sq);
#endif

#endif
