# GTA VI Flying Cars notices

GTA VI Flying Cars is a free, unofficial fan project for offline story mode only. It isn't affiliated with or endorsed by Rockstar Games, Take-Two Interactive or Sony Interactive Entertainment.

Use it only with a copy of the game you own. Don't use it online or in multiplayer. Running unauthorized software can violate the [PS5 System Software License Agreement](https://www.playstation.com/en-us/legal/ps5-ssla/) and put access to PlayStation services at risk. Back up your saves first. The mod comes without a warranty.

## Source and binary licenses

The [MIT License](LICENSE) covers my original source code. It doesn't grant rights to the game, its assets, trademarks or third-party code.

I distribute the complete `gta6-flying-cars.elf` under the [GNU General Public License version 3](COPYING.GPLv3). The build statically links the startup and runtime code in `crt1.o` and system call wrappers from [ps5-payload-dev/sdk v0.50](https://github.com/ps5-payload-dev/sdk/releases/tag/v0.50). Those files are licensed under GPL version 3 or later.

- Runtime and system call wrappers © 2024, 2025, 2026 John Törnblom.
- `crt/kernel_procio.c` © 2026 John Törnblom, idlesauce and sleirsgoevy.

The ELF carries the MIT license, these notices and GPLv3 in the `.license`, `.notices` and `.gpl3` sections.

## Corresponding Source

Download [`gta6-flying-cars-source.tar.gz`](https://github.com/gabeparra/gta6-flying-cars/releases/download/v0.2.2/gta6-flying-cars-source.tar.gz) from the same release as the ELF. It contains the mod source, tests, build scripts, licenses and notices, plus the full SDK v0.50 source archive in `.toolchain/`. The automatic GitHub source archives contain only the mod repository.

To package the source, run `./src/build.sh source` in the same checkout you used for the ELF. Offer the archive in `build/` alongside the matching ELF at no extra charge for as long as you offer that binary.

The build pins [SDK v0.50](https://github.com/ps5-payload-dev/sdk/releases/tag/v0.50) to commit [`4122b714c7e7a9449d403812b9d640bf7a55af3f`](https://github.com/ps5-payload-dev/sdk/tree/4122b714c7e7a9449d403812b9d640bf7a55af3f).

| SDK input | SHA-256 |
| --- | --- |
| [Bundled source archive](https://github.com/ps5-payload-dev/sdk/archive/4122b714c7e7a9449d403812b9d640bf7a55af3f.tar.gz) | `8c89615413d5d39624d8474c3dc414c45158a95e32107599163a2c71c4e280b4` |
| [Prebuilt SDK ZIP](https://github.com/ps5-payload-dev/sdk/releases/download/v0.50/ps5-payload-sdk.zip) | `2993a69e52fea04a32bf1753318fc60b3f918ab635bdf946870e7d1849557bb2` |

On Linux, install a C11 compiler, Make, Clang, LLD, LLVM tools including `llvm-config`, Python 3, GNU tar, gzip, coreutils, file and binutils. The default `./src/build.sh test ps5 inspect` also uses curl and unzip to fetch the prebuilt SDK.

To rebuild offline, start in the unpacked `gta6-flying-cars/` directory and build the SDK from the bundled source.

```sh
sdk=sdk-4122b714c7e7a9449d403812b9d640bf7a55af3f
echo "8c89615413d5d39624d8474c3dc414c45158a95e32107599163a2c71c4e280b4  .toolchain/$sdk.tar.gz" | sha256sum -c -
tar -xzf ".toolchain/$sdk.tar.gz"
make -C "$sdk" DESTDIR="$PWD/local-sdk" install
PS5_PAYLOAD_SDK="$PWD/local-sdk" ./src/build.sh test ps5 inspect
```

## Flight model and game addresses

The flight model is original C code inspired by the feel of the classic `RIPAZHA` flying-car cheat in *Grand Theft Auto: San Andreas*. It calculates lift, drag, thrust and steering from the car's motion and the driver's inputs.

I cross-checked factual memory addresses and relative virtual addresses (RVAs) for PS5 build `PPSA38500` version `01.002.001` against [ZiZc3/VI-Patch](https://github.com/ZiZc3/VI-Patch), [voidgrain/vice-suite](https://github.com/voidgrain/vice-suite), [XeMo/basic-menu-src](https://github.com/insertwhatever/basic-menu-src) and [Kuroosh/vice-mod-menu-ps5](https://github.com/Kuroosh/vice-mod-menu-ps5). VI-Patch also served as a reference for PS5 memory access. The build doesn't include source files from those projects.
