<h1 align="center">GTA VI Flying Cars</h1>

<p align="center">
  <strong>RIPAZHA flying cars payload for Grand Theft Auto VI on PS5.</strong><br>
</p>

<p align="center">
  <code>v0.2.2</code> &nbsp;&middot;&nbsp;
  <code>PS5 / PS5 Pro</code> &nbsp;&middot;&nbsp;
  <code>PPSA38500</code> &nbsp;&middot;&nbsp;
  <code>01.002.001</code>
</p>

---

GTA VI Flying Cars brings the flying-car feel of the `RIPAZHA` cheat from *Grand Theft Auto: San Andreas* to *GTA VI* on jailbroken PS5 and PS5 Pro consoles. Every land vehicle you drive works automatically, with no per-car setup. Take off from a straight stretch of road, bank through a turn, lock in cruise control, then ease off the throttle and glide back down.

> GTA VI Flying Cars is a free, unofficial fan project for offline story mode only. It isn't affiliated with or endorsed by Rockstar Games, Take-Two Interactive or Sony Interactive Entertainment.
>
> Use it only with a copy of the game you own. Don't use it online or in multiplayer. Running unauthorized software can violate the [PS5 System Software License Agreement](https://www.playstation.com/en-us/legal/ps5-ssla/) and put access to PlayStation services at risk. Back up your saves first. The mod comes without a warranty.

---

## Run Payload

1. Download `gta6-flying-cars.elf` from [Releases](https://github.com/gabeparra/gta6-flying-cars/releases/latest).
2. Send `gta6-flying-cars.elf` with your PS5 payload loader (for example `etaHEN` or `Relapse` ELF loader on port `9021`). You can send it **before or after** starting GTA VI.
   ```sh
   socat -u OPEN:gta6-flying-cars.elf,rdonly TCP4:<PS5_IP>:9021,connect-timeout=3
   ```
   Or with `nc`:
   ```sh
   nc -n --send-only -w 3 <PS5_IP> 9021 < gta6-flying-cars.elf
   ```
3. Start or return to GTA VI. A PS5 notification appears once the payload attaches.

Compatible with [VI-Patch](https://github.com/ZiZc3/VI-Patch). Diagnostic logs are written on the PS5 to `/data/gta6-flying-cars/payload.log` and `klog`.

> [!IMPORTANT]
> Built for game build **`PPSA38500` version `01.002.001`** only. The payload verifies the `01.002.001` fingerprint before hooking anything and only activates in free-roam.

---

## Getting airborne

Flight starts off. While driving, hold **L1 + R1** and tap **D-pad Up** to toggle it on or off (a PS5 notification confirms the change). Hold **R2** to accelerate. At about **54 km/h (34 mph)**, pull back on the left stick to lift the nose. Below takeoff speed (or with the left stick centered), ground driving stays stock. Boats, helicopters, and planes are skipped automatically so they keep their stock handling.

| DualSense control | In flight |
| --- | --- |
| **L1 + R1 + D-pad Up** | Toggle flying cars on or off |
| **Left stick back / forward** | Pitch the nose up or down |
| **Left stick left / right** | Bank into a coordinated turn |
| **R2** | Apply forward thrust |
| **L2** | Apply the airbrake (also cancels cruise control) |
| **L3 (in flight) / L1 + R1 + Cross** | Toggle airborne cruise control (locks speed and altitude hands-off) |
| **Release stick and triggers** | Gently auto-level and glide down |
| **L1 + R1 + D-pad Left** | Toggle landing assistance (on by default) |
| **L1 + R1 + D-pad Right** | Toggle floating traffic when you bump another car (off by default) |
| **L1 + R1 + D-pad Down** | Toggle the optional LAN HTTP status and tuning server on port `9136` (on by default) |

---

## What's new in v0.2.2

The release now includes a source bundle with the complete SDK source for offline builds. The [notices](NOTICES.md) explain how to use it.

## What's new in v0.2.1

The ELF now includes the licenses and notices. The title ID check uses a new parser. Flight handling is unchanged.

## What's new in v0.2

- **Airborne Cruise Control:** Click `L3` while flying (or press `L1 + R1 + Cross`) to lock your current airspeed and altitude hands-off while steering freely with the left stick. Hold `R2` to raise cruise speed, pitch to change altitude, and tap `L2` (or touch down) to disengage.
- **Fixed mid-air drops on radio and pause:** Opening the radio wheel, weapon wheel, or pause menu while flying no longer kills momentum or drops the car out of the sky.
- **Smoother takeoff, steering, and 30fps handling:** Lowered takeoff speed to ~54 km/h (34 mph), cleaned up tire unsticking at 30fps, masked GTA's native mid-air left-stick flip torque while flying, and calmed pitch/bank rates to stop shaking.
- **Boats, helicopters, and planes stay stock:** Non-car vehicles are now skipped automatically for both player flight and floating traffic.
- **Better landings:** Cushions hands-off glides, keeps vehicle parts repaired through landing bounces while soft landing is on, and drops naturally when stopped instead of hovering in place.

---

## Live tuning and status (optional)

While the payload is running, you can read telemetry or adjust aerodynamics over your LAN on port `9136`:

```sh
# Live telemetry and status
curl http://<PS5_IP>:9136/status

# Aerodynamic multipliers (0.25 to 2.0, default 1.0)
curl -X PUT http://<PS5_IP>:9136/tuning/lift/1.15
curl -X PUT http://<PS5_IP>:9136/tuning/thrust/1.25
curl -X PUT http://<PS5_IP>:9136/tuning/drag/0.85

# Feature toggles (0 or 1)
curl -X PUT http://<PS5_IP>:9136/toggle/flight/1
curl -X PUT http://<PS5_IP>:9136/toggle/cruise/1
curl -X PUT http://<PS5_IP>:9136/toggle/soft_landing/1
curl -X PUT http://<PS5_IP>:9136/toggle/npc_float/1
```

---

## Build from source

From the repository root on Linux (with `make`, `clang`, `llvm-objdump`, `python3`, `curl`, and `unzip`):

```sh
# Build the PS5 payload (downloads and SHA-256 checks ps5-payload-sdk v0.50 into .toolchain/)
./src/build.sh ps5

# Check all three embedded notices and inspect ELF headers and cave relocations
./src/build.sh inspect

# Build and run the Linux flight physics tests, HTTP tests, and runway replay
./src/build.sh test
./src/build.sh run

# Package the mod and the pinned SDK source as build/gta6-flying-cars-source.tar.gz
./src/build.sh source
```

The PS5 binary is written to `build/gta6-flying-cars.elf`. If you already have `ps5-payload-sdk` installed locally, pass `PS5_PAYLOAD_SDK=/path/to/ps5-payload-sdk`.

---

## Credits & License

The [flight model](src/flight.c) is an original C implementation inspired by the feel of the classic `RIPAZHA` flying-car cheat in *Grand Theft Auto: San Andreas*.

Thanks to [ZiZc3/VI-Patch](https://github.com/ZiZc3/VI-Patch), [voidgrain/vice-suite](https://github.com/voidgrain/vice-suite), [XeMo/basic-menu-src](https://github.com/insertwhatever/basic-menu-src) and [Kuroosh/vice-mod-menu-ps5](https://github.com/Kuroosh/vice-mod-menu-ps5) for the PS5 address and offset research.

My original source code is available under the [MIT License](LICENSE). The compiled `gta6-flying-cars.elf` includes runtime code from [ps5-payload-dev/sdk v0.50](https://github.com/ps5-payload-dev/sdk/releases/tag/v0.50) and is distributed under [GNU GPL v3.0](COPYING.GPLv3). See [NOTICES.md](NOTICES.md) for credits, Corresponding Source and build instructions.
