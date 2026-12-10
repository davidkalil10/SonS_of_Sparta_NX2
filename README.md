# Sons_of_Sparta_NX2

Experimental homebrew port/runner for **God of War: Sons of Sparta (PS4 — `CUSA57767`)** on the **Nintendo Switch 2**, built on top of the [bloodborne-ounce](https://github.com/cpypwn/bloodborne-ounce) PS4-to-Switch 2 architecture.

> **Disclaimer:** No copyrighted game files, firmware files, encryption keys, or recompiled game code are distributed in this repository. You must supply your own legally dumped, decrypted PS4 copy of *God of War: Sons of Sparta* (`CUSA57767`). This project is not affiliated with Sony Interactive Entertainment, Santa Monica Studio, Mega Cat Studios, or Nintendo.

## Status

**Active bring-up (Phase 4 — First Real Visuals on Switch 2, `0.1.0-beta.60`)**
- **First rendered frames on Switch 2 hardware:** *God of War: Sons of Sparta* (`CUSA57767`) boots through `eboot.bin`, Unity 2022 LTS, IL2CPP, and Vulkan 1.4 / OunceVK (NVK) with **zero crashes**, reaching and rendering the **Sony Interactive Entertainment** splash screen in 1920×1080!
- **All 12 PS4 modules pre-linked (`runtime_prepare.c`):** `libc.prx`, `libSceFios2.prx`, `PS4Util.prx`, `Il2cppUserAssemblies.prx`, `libSceNpToolkit2.prx`, plus all 7 Unity native plugins in `Media/Plugins/` (`libfmod.prx`, `libfmodstudio.prx`, `libresonanceaudio.prx`, `SaveData.prx`, `CommonDialog.prx`, `UnityNpToolkit2.prx`, `lib_burst_generated.prx`).
- **CPU / JIT (`bbcpu` + kaiHEN):** x86-64 → ARM64 JIT running on Switch 2 with staging-window branch patching (`a64_w()` fix for `jp`/`jnp`), plus SSE4.1/SSE4.2/SSSE3/AVX1 vector instruction coverage (`(V)PCMP*STR*`, `VTESTPD`, `(V)PMOVSX/ZX*`, `(V)PHMINPOSUW`, etc.).
- **OS / HLE (`runner/`):**
  - Automatic in-memory restoration of backport-patched PLT stubs (`scePthreadSem*`) in `Il2cppUserAssemblies.prx`.
  - Suffix-agnostic PS4 NID matching (`bb_nid_eq`), dynamic module/symbol lookup (`sceKernelLoadStartModule` / `sceKernelDlsym`), real `PT_GNU_EH_FRAME` unwind tables (`sceKernelGetModuleInfoForUnwind`), FreeBSD/PS4 `_umtx_op` via Horizon futex, `mmap`/`munmap`, `EventFlags`, inline `sem_t`, and `scePthreadOnce`.
  - Real FMOD audio output via `sceAudioOutOutputs` (`audren`), `SaveData2`, PS4 dialogs, offline `NpToolkit2`, `libScePad`/`libSceMove` stubs, and async non-blocking diagnostic logging.
- **Built-in GitHub OTA Auto-Updater** right in the Switch 2 launcher (**Update → Beta / Official** channels) with HTTPS download, `NRO0` validation, and `envSetNextLoad` relaunch.

### Progress Checklist
- [x] Boot pipeline, Switch 2 launcher rebrand, original homebrew icon, & GitHub OTA Auto-Updater
- [x] Pre-linking core PS4 + IL2CPP PRXs (168+ MiB) & automatic PLT backport restoration
- [x] Unity Engine & IL2CPP startup (`boot.config`, `global-metadata.dat`, `globalgamemanagers`, worker threads)
- [x] Vulkan 1.4 / OunceVK 1920×1080 display & first real rendered frames (**Sony Interactive Entertainment** logo)
- [x] Pre-linking Unity native plugins (`Media/Plugins/*.prx`, `libSceNpToolkit2.prx`), FMOD audio (`sceAudioOutOutputs`), `SaveData2`, and async logging (`0.1.0-beta.60`)
- [ ] Advance past splash screens into the Title Screen & Main Menu
- [ ] In-game playable testing, audio/input verification, and performance tuning
- [ ] Optional static AOT recompilation (`bbrecomp`) & debug log cleanup

For the complete engineering journal, technical decisions, discoveries, and Run 1–48 history, see [docs/PORTING_LOG.md](docs/PORTING_LOG.md).

## Architecture

| Layer | Technology | Role |
|---|---|---|
| **CPU** | `bbcpu` + `kaihen-jit.o` (+ optional `bbrecomp` AOT) | Translates PS4 x86-64 code to Switch 2 ARM64 via kaiHEN RO code mapping |
| **GPU** | `renderer/` (shadPS4 video core + shader recompiler) + **OunceVK** | Translates PS4 GCN commands & shaders to SPIR-V / Vulkan 1.4 on Switch 2 |
| **OS / HLE** | `runner/` (`libSce*` on `libounce`) | PS4 ELF/PRX loader, memory, threads, sync, FS, pad, audio (FMOD/ATRAC9), saves, dialogs, trophies |

## SD Card Layout (Switch 2 / kaiHEN)

Place the NRO and your decrypted PS4 game dump in:

```text
sdmc:/switch/sons-of-sparta-nx2/
├── sons-of-sparta-nx2.nro
├── CUSA57767/
│   ├── eboot.bin
│   ├── Media/
│   ├── sce_module/
│   ├── sce_sys/
│   └── ... (game data)
├── config.ini          (created automatically on first run)
├── user/               (saves, trophies)
└── logs/               (sos-diagnostic.log & sos-fault-*.txt — kept for last 10 runs)
```

Requires a Nintendo Switch 2 running **kaiHEN 20261201.1** or newer.

## Building

### Option 1 — GitHub Actions (Recommended for JIT bring-up)
Push to `main` or trigger the **Build Switch 2 NRO (JIT/Interpreter)** workflow manually in the **Actions** tab. It uses `devkitpro/devkita64` + `ounce-devkit-20261117` to build `sons-of-sparta-nx2.nro` (`BB_RECOMP=0`, with kaiHEN JIT enabled), uploads it as a workflow artifact, and publishes rolling builds to the `beta` GitHub Release (installable directly from the Switch 2 launcher via **Update → Beta**).

### Option 2 — Local Build (Linux / macOS / WSL2)
Install `devkitPro` (`devkitA64`, `switch-tools`, `switch-zlib`, `switch-libpng`, `switch-mbedtls`), [ounce-devkit `devkit-20261117`](https://github.com/ouncebrew/ounce-devkit/releases/tag/devkit-20261117), `cmake` >= 3.24, `clang`, and `python3`:

```bash
DEVKITPRO=/opt/devkitpro BB_RECOMP=0 BB_LABEL=0.1.0-dev BB_ICON="$PWD/release/icon.jpg" bash build.sh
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
