# SonS_of_Sparta_NX2

Experimental homebrew port/runner for **God of War: Sons of Sparta (PS4 — `CUSA57767`)** on the **Nintendo Switch 2**, built on top of the [bloodborne-ounce](https://github.com/cpypwn/bloodborne-ounce) PS4-to-Switch 2 architecture.

> **Disclaimer:** No copyrighted game files, firmware files, encryption keys, or recompiled game code are distributed in this repository. You must supply your own legally dumped, decrypted PS4 copy of *God of War: Sons of Sparta* (`CUSA57767`). This project is not affiliated with Sony Interactive Entertainment, Santa Monica Studio, Mega Cat Studios, or Nintendo.

## Status

**Active bring-up (Phase 2 — Inside Unity Engine `eboot.bin`)**
- All 4 linked PS4 modules (`libc.prx`, `libSceFios2.prx`, `PS4Util.prx`, and `Il2cppUserAssemblies.prx` — 168 MiB total) initialize cleanly and return `0`.
- Automatic in-memory restoration of backport-patched PLT stubs (`scePthreadSem*`) in `Il2cppUserAssemblies.prx`.
- Suffix-agnostic PS4 NID matching, full shadPS4 `bbgpu_resolve` (Vulkan 1.4 / OunceVK), AVX/SSE4.2 `vpcmpistri` in `bbcpu`, virtual `/dev/urandom`, `EventFlags`, `scePthreadSem`, `scePthreadOnce`, and `libScePosix` HLE.
- **Built-in GitHub Auto-Updater** right in the Switch 2 launcher (**Update → Beta / Official** channels) with automatic NRO validation and `envSetNextLoad` relaunch.

For the full engineering journal, decisions, discoveries, and error/fix history, see [docs/PORTING_LOG.md](docs/PORTING_LOG.md).

## Architecture

| Layer | Technology | Role |
|---|---|---|
| **CPU** | `bbcpu` + `kaihen-jit.o` (+ optional `bbrecomp` AOT) | Translates PS4 x86-64 code to Switch 2 ARM64 via kaiHEN RO code mapping |
| **GPU** | `renderer/` (shadPS4 video core + shader recompiler) + **OunceVK** | Translates PS4 GCN commands & shaders to SPIR-V / Vulkan on Switch 2 |
| **OS / HLE** | `runner/` (`libSce*` on `libounce`) | PS4 ELF/PRX loader, memory, threads, sync, FS, pad, audio (ATRAC9), saves, trophies |

## SD Card Layout (Switch 2 / kaiHEN)

Place the NRO and your decrypted PS4 game dump in:

```text
sdmc:/switch/sons-of-sparta-nx2/
├── sons-of-sparta-nx2.nro
├── CUSA57767/
│   ├── eboot.bin
│   ├── sce_module/
│   ├── sce_sys/
│   └── ... (game data)
├── config.ini          (created automatically on first run)
├── user/               (saves, trophies)
└── logs/               (sos-diagnostic.log — kept for last 10 runs)
```

Requires a Nintendo Switch 2 running **kaiHEN 20261201.1** or newer.

## Building

### Option 1 — GitHub Actions (Recommended for JIT bring-up)
Push to `main` or trigger the **Build Switch 2 NRO (JIT/Interpreter)** workflow manually in the **Actions** tab. It uses `devkitpro/devkita64` + `ounce-devkit-20261117` to build `sons-of-sparta-nx2.nro` (`BB_RECOMP=0`, with kaiHEN JIT enabled) and uploads it as a workflow artifact.

### Option 2 — Local Build (Linux / macOS / WSL2)
Install `devkitPro` (`devkitA64`, `switch-tools`, `switch-zlib`, `switch-libpng`, `switch-mbedtls`), [ounce-devkit `devkit-20261117`](https://github.com/ouncebrew/ounce-devkit/releases/tag/devkit-20261117), `cmake` >= 3.24, `clang`, and `python3`:

```bash
DEVKITPRO=/opt/devkitpro BB_RECOMP=0 BB_LABEL=0.1.0-dev bash build.sh
```

Output: `build/sons-of-sparta-nx2.nro`.

## Credits & Licenses

This project is derived from and heavily relies on:
- [bloodborne-ounce](https://github.com/cpypwn/bloodborne-ounce) (GPL-3.0-or-later)
- [shadPS4](https://github.com/shadps4-emu/shadPS4) (video core, shader recompiler)
- [bloodborne-native](https://github.com/bloodborne-native) (`bbcpu`, `bbrecomp`)
- [ounce-devkit](https://github.com/ouncebrew/ounce-devkit) (`libounce`, `OunceVK`, `libkaihen`)
- [Zydis](https://github.com/zyantific/zydis), [LibAtrac9](https://github.com/Thealexbarney/LibAtrac9), [SDL3](https://github.com/libsdl-org/SDL), and all third-party libraries listed in `third_party/`.

See [LICENSE](LICENSE) for full licensing details.
