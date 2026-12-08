# Porting Log — God of War: Sons of Sparta (PS4) → Nintendo Switch 2

Registro técnico contínuo de decisões, descobertas, erros, acertos e próximos passos do projeto `SonS_of_Sparta_NX2`.

---

## 2026-12-08 — Fase 0 & Fase 1: Análise da Base e Setup Inicial

### Contexto
- **Jogo alvo:** *God of War: Sons of Sparta* — versão nativa de **PlayStation 4** (`CUSA57767`, lançada em 16/11/2026; engine **Unity 2022 LTS com IL2CPP**, 2D Metroidvania em pixel art).
- **Base escolhida:** [`cpypwn/bloodborne-ounce`](https://github.com/cpypwn/bloodborne-ounce).

### Descobertas técnicas importantes
1. **JIT x86-64 → ARM64 já incluso via kaiHEN:**
   - Embora o README do `bloodborne-ounce` foque na recompilação estática (`bbrecomp`), o `runner/bootrun/CMakeLists.txt` linka `kaihen-jit.o` e `runner/cpu/bb_switch_jit.c` (`bbcpu_jit_run`), que usa o mapeamento de código RO do kaiHEN para traduzir x86-64 → ARM64 em tempo de execução.
   - **Impacto:** Podemos compilar o `.nro` com `BB_RECOMP=0` **100% no GitHub Actions** (sem nenhum arquivo do jogo) e já testar o jogo com JIT real no Switch 2 antes de investir em recompilação estática AOT!
2. **Renderer genérico pronto:**
   - `renderer/games/game_profile.h` confirma que o core gráfico (shadPS4 GCN → SPIR-V → OunceVK) roda qualquer jogo PS4 no caminho genérico quando `BB_GAME_PROFILE=none` ou quando o `TITLE_ID` não bate com Bloodborne.
3. **Linkagem de PRXs no loader:**
   - `runner/runtime/src/runtime_prepare.c` (`bb_boot_link`) já suporta linkar PRXs de `sce_module/`, mas originalmente exigia rigidamente `libc.prx` e `libSceFios2.prx`.
   - **Risco mapeado para Unity PS4:** Jogos Unity (IL2CPP) no PS4 podem trazer PRXs extras em `sce_module/` (ex.: `Il2CppUserAssemblies.prx`, plugins nativos, etc.). Precisaremos inspecionar o dump real de `CUSA57767` assim que o download terminar.
4. **Bloqueios específicos do Bloodborne encontrados e removidos:**
   - `runtime_prepare.c`: checagem de SHA-256 `SUPPORTED_IMAGE` (bloqueava qualquer `eboot.bin` diferente do Bloodborne 1.09).
   - `boot_stage.c`: compilação obrigatória de `romfs:/Bloodborne.xml`.
   - `main.c`: `BB_DIR` fixo em `bloodborne-ounce`, lista `GAME_IDS` só de Bloodborne, `bb_frame_rate_init`, `bb_switch_natives_load`, `route_new_delete`, `bb_switch_online_*`, e `gpu_config` fixo em `"Bloodborne"` / `"CUSA00900"`.

### Decisões tomadas
- **Estratégia de build:** Usar **GitHub Actions** (`.github/workflows/build.yml` com `devkitpro/devkita64:latest` + `ounce-devkit-20261117.tar.xz`) para gerar `sons-of-sparta-nx2.nro` (`BB_RECOMP=0`) sem precisar instalar `ounce-devkit` localmente por enquanto.
- **Isolamento legal/limpo:** Nunca versionar `eboot.bin`, PRXs, assets ou C recompilado do jogo no repositório.
- **Alterações aplicadas nesta etapa:**
  - `runner/runtime/src/runtime_prepare.c`: SHA-256 do Bloodborne agora só é exigido se `BB_REQUIRE_BLOODBORNE=1`; PRXs em `MODULES[]` passaram a ser opcionais (verificados via `fopen` antes de carregar).
  - `runner/boot/boot_stage.c`: `patch_xml` opcional (`NULL` ou `""` pula `bb_patches_build`).
  - `runner/bootrun/source/main.c`:
    - Pasta no SD alterada para `sdmc:/switch/sons-of-sparta-nx2/`.
    - Detecção de `CUSA57767` + varredura automática de qualquer subpasta contendo `eboot.bin`.
    - Leitura dinâmica de `TITLE_ID` e `TITLE` via `sce_sys/param.sfo` para o renderer + `BB_GAME_PROFILE=none`.
    - Desativados hooks específicos do Bloodborne (`bb_frame_rate_init`, `bb_switch_natives_load`, `route_new_delete`, `bb_switch_online_*`, cheats/patches de Bloodborne).
    - Logs renomeados para `logs/sos-diagnostic.log`.
  - `runner/bootrun/CMakeLists.txt` & `build.sh`: NACP renomeado para `"Sons of Sparta"` e saída para `build/sons-of-sparta-nx2.nro`.
  - `.github/workflows/build.yml`: pipeline CI para gerar o `.nro` de Switch 2 automaticamente.

### Erros e correções no CI (GitHub Actions)
- **Erro 1 (`dkp-pacman` retornando HTTP 403 em `pkg.devkitpro.org`):** O servidor `pkg.devkitpro.org` bloqueia IPs de runners do GitHub Actions. Como a imagem `devkitpro/devkita64:latest` já vem com `devkitA64`, `switch-tools`, `switch-zlib`, `switch-libpng` e `switch-mbedtls` pré-instalados, removemos o `dkp-pacman -Syu` do workflow e passamos apenas a validar os arquivos já presentes no container.
- **Erro 2 (`ounce-devkit-20261117.tar.xz` sem `install.sh` interno):** O tarball do release `devkit-20261117` é extraído diretamente em `$DEVKITPRO` (`tar -xJf ... -C "$DEVKITPRO"`), e não contém `install.sh` dentro dele. Corrigido no workflow.

---

## 2026-12-08 — Fase 2: Inspeção do Dump Real (`CUSA57767` v01.01) e Resolução de NIDs/PRXs

### Estrutura descoberta no dump PS4 (`CUSA57767` A0101)
- `eboot.bin`: **29,59 MiB** (Unity 2022 LTS PS4 runtime).
- `Media/Modules/Il2cppUserAssemblies.prx`: **129,66 MiB** (toda a lógica IL2CPP do jogo, importada diretamente por `eboot.bin` — 5 símbolos!).
- `Media/Modules/PS4Util.prx`: **6 KiB** (importada por `Il2cppUserAssemblies.prx` — 2 símbolos).
- `sce_module/libc.prx` (1,37 MiB) e `sce_module/libSceFios2.prx` (457 KiB).
- Plugins Unity em `Media/Plugins/`: `libfmod.prx`, `libfmodstudio.prx`, `libresonanceaudio.prx`, `lib_burst_generated.prx`, `SaveData.prx`, `CommonDialog.prx`, `UnityNpToolkit2.prx`.
- Tamanho total da imagem linkada (`eboot.bin` + `libc` + `Fios2` + `PS4Util` + `Il2cppUserAssemblies`): **~161 MiB**, cabendo com folga no `MAX_IMAGE = 512 MiB` do `runtime_prepare.c`.

### Descobertas críticas (que teriam impedido o boot)
1. **Sufixos `#<LibID>#<ModID>` nos NIDs:**
   - O `bloodborne-ounce` comparava NIDs com `strcmp(name, "f7uOxY9mM1U#p#J")` incluindo o sufixo `#p#J` específico da tabela de bibliotecas do Bloodborne.
   - No *Sons of Sparta*, os mesmos NIDs vêm com sufixos diferentes (`#p#O`, `#q#o`, `#K#K`, `#L#J`).
   - **Correção:** Criado `runner/boot/bb_nid_eq.h` (`bb_nid_eq(a, b)`, compara até `#` ou `\0`) e aplicado em `import_names.h`, `main.c` e em todos os 11 módulos HLE (`hle`, `file`, `savedata`, `ps4mem`, `thread`, `sync`, `rwlock`, `sema`, `pad`, `audio`, `rtc`).
   - **Resultado imediato:** **503/813** imports do `eboot.bin` e **281/355** do `Il2cppUserAssemblies.prx` já passaram a resolver automaticamente!
2. **Whitelist `owned[]` no `bb_switch_bbgpu.c`:**
   - `renderer/shim/bbgpu.cpp` (`bbgpu_resolve`) já conhece todos os símbolos GNM/VideoOut do shadPS4 sem sufixo, mas `renderer/bridge/bb_switch_bbgpu.c` restringia a resolução à lista `owned[]` do Bloodborne.
   - **Correção:** `bb_switch_bbgpu_resolve` agora consulta `bbgpu_resolve(nid)` diretamente, liberando todas as chamadas `libSceGnmDriver` e `libSceVideoOut` suportadas pelo shadPS4 para o Unity.
3. **Linkagem estática dos módulos Unity (`bb_boot_link`):**
   - Adicionados `Media/Modules/PS4Util.prx` e `Media/Modules/Il2cppUserAssemblies.prx` em `MODULES[]` de `runner/runtime/src/runtime_prepare.c` (em ordem de dependência: `libc` → `libSceFios2` → `PS4Util` → `Il2cppUserAssemblies`).

### Erros e correções no 1º Boot no Switch 2
- **Erro 3 (Crash imediato antes do `main()` — volta ao `hbmenu` sem criar `logs/`):**
  - Diagnóstico via `userAppInit()` + `early_abort_handler` + `symbols.txt`:
    `Common::FS::UserPaths` (`renderer/shadps4/common/path_util.cpp`) roda como construtor estático C++ em `__libc_init_array` (antes do `main()`) e chamava `std::filesystem::create_directory("sdmc:/switch/bloodborne-ounce/user")`. Como a pasta pai `bloodborne-ounce` não existia no SD, `create_directory` lançava `std::filesystem::filesystem_error` → `std::terminate()` → `abort()`.
  - **Correção:** Como `userAppInit()` roda **antes** de `__libc_init_array` e `path_util.cpp` respeita `getenv("BB_GPU_USER_DIR")`, passamos a criar `BB_DIR` e `BB_DIR "/user"` e definir `setenv("BB_GPU_USER_DIR", BB_DIR "/user", 1)` dentro de `userAppInit()` em `runner/bootrun/source/main.c` (sem precisar recompilar o renderer!).

### Marco 1 — Primeiro código x86-64 do *Sons of Sparta* executando no Switch 2 com JIT + Vulkan 1.4!
- No `sos-diagnostic.log` (run 1):
  - **168 MiB** de imagem linkada (`eboot.bin` + `libc.prx` + `libSceFios2.prx` + `PS4Util.prx` + `Il2cppUserAssemblies.prx`) mapeados com sucesso em `0x34ef801000`.
  - **Renderer Vulkan 1.4 / OunceVK (NVK 26.2.2)** inicializou limpo para `CUSA57767 / God of War Sons of Sparta`.
  - **kaiHEN JIT (`x86-64 → ARM64`)** alocou 16 MiB e executou o código real de entrada do `libc.prx` até parar limpo no 1º import ainda não implementado: `rNhWz+lvOMU` (`_sceKernelSetThreadDtors`).
- **Ação feita:** Criado `runner/hle/bb_switch_unity_hle.inc` implementando o primeiro lote de imports de startup do `libc.prx` + Unity PS4 (`_sceKernelSetThreadDtors`, `_sceKernelSetThreadAtexitCount`, `_sceKernelSetThreadAtexitReport`, `__pthread_cxa_finalize`, `scePthreadKey*` / TLS, `sceKernelIsNeoMode`, `sceKernelGetCpumode*`, `sceKernelGet*SdkVersion`, `sceKernelGetProcessName`, `sceKernelGetFsSandboxRandomWord`, `sceKernelMprotect`/`Mlock`/`Munlock`, `sceKernelInstallExceptionHandler`/`RaiseException`, `nanosleep`, `getpid`, `signal`).

- **Run 2 (`2f16c97`):** Passou `_sceKernelSetThreadDtors`, executou 46 ms de código JIT em `libc.prx` e parou limpo em `bnZxYgAFeA0` (`sceKernelGetSanitizerNewReplaceExternal`).
  - **Ação feita:** Adicionados `sceKernelGetSanitizerNewReplaceExternal` / `MallocReplaceExternal` / `IsAddressSanitizerEnabled`, `sceKernelSleep`, `scePthreadGetname`, `scePthreadCondattrInit`/`Destroy`, `pthread_rwlock_rdlock`/`wrlock`/`unlock` (aliases POSIX em `bb_switch_rwlock.c`), `sceKernelChmod`, `sceKernelUtimes`, `sceKernelConvertLocaltimeToUtc`/`UtcToLocaltime`, `sceSysmoduleGetModuleInfoForUnwind`.

- **Run 3 (`6df10e5`):** Passou `sceKernelGetSanitizerNewReplaceExternal` (50 ms de código JIT em `libc.prx`, funções faltantes caíram de 344 → 326) e parou em `NWtTN10cJzE` (`sceLibcHeapGetTraceInfo` em `libSceLibcInternalExt`).
  - **Ação feita:** Adicionados `sceLibcHeapGetTraceInfo`, `sceDiscMapRequestToBlockRangeWithoutBitmap` (`fJgP+wqifno`, conforme `shadPS4`), `sceSysmoduleLoadModuleInternalWithArg`, `sceKernelInternalMemoryGetModuleSegmentInfo`, `sceKernelGetModuleInfoForUnwind`, `sceKernelGetModuleInfoFromAddr` e `sceKernelDebugRaiseException*`.

- **Run 4 (`c6b3a9b`):** **MARCO 2!** `libc.prx` terminou a inicialização e o jogo já alocou **256 MiB de Direct Memory PS4** (`MEMORY: PS4 direct memory: 256 MiB at 0 MiB`), parando em `DGMG3JshrZU` (`sceKernelSetVirtualRangeName`).
  - **Ação feita:** Ligados em `bb_switch_ps4mem.c` `sceKernelSetVirtualRangeName` (`DGMG3JshrZU`), `sceKernelMapNamedDirectMemory` (`NcaWUxfMNIQ`), `sceKernelAllocateMainDirectMemory` (`B+vc2AO2Zrc`) e `sceKernelCheckedReleaseDirectMemory` (`hwVSPCmp5tM`); e em `bb_switch_unity_hle.inc` implementados **PS4 EventFlags** completos (`Create`/`Delete`/`Set`/`Clear`/`Cancel`/`Wait`), `sceKernelGetTscFrequency`, `sceKernelGetProcessTimeCounter`/`Frequency`, `sceKernelUuidCreate`, `scePthreadGetthreadid`, `sceAudioOutSetMixLevelPadSpk`, `sceUserServiceGetUserColor` e `sceSystemService*`.

- **Run 5 (`0385212`):** Passou todas as 22 novas funções HLE (`sceKernelSetVirtualRangeName`, mutexes, `clock_gettime`, `memset`, alocação e mapeamento de 256 MiB de Direct Memory) e bateu na primeira instrução x86-64 AVX/SSE4.2 ainda não suportada pelo `bbcpu`: **`vpcmpistri`** (`c4 e3 79 63 c8 00`, usada pelo `libc.prx` do SDK 5.05+).
  - **Ação feita:** Implementadas todas as 8 variantes SSE4.2/AVX de comparação de strings (`PCMPISTRI`, `VPCMPISTRI`, `PCMPISTRM`, `VPCMPISTRM`, `PCMPESTRI`, `VPCMPESTRI`, `PCMPESTRM`, `VPCMPESTRM`) em `runner/bbcpu/src/cpu/interp_vec.c`, e ajustado o cache do CI com `restore-keys` para recompilar apenas `libbbcpu-switch2.a` (~5s) reaproveitando o `renderer` em cache!

- **Run 6 (`d96e123`):** **MARCO 3!** `vpcmpistri` funcionou de primeira — **todos os 3 módulos de sistema (`libc.prx`, `libSceFios2.prx`, `PS4Util.prx`) inicializam 100% e retornam `0`**, e o JIT entrou no `Il2cppUserAssemblies.prx` (130 MiB do código do jogo)!
  - **Descoberta incrível (stubs do backport PS4):** O backport PS4 (tanto 5.05 quanto 7.00-12.50, já que o jogo original é de FW 13.x) sobrescreveu 6 entradas da tabela PLT em `Il2cppUserAssemblies.prx` (`0x1218`, `0x1248`, `0x1388`, `0x13b8`, `0x1528`, `0x1558`, correspondentes às funções `scePthreadSemInit`/`Destroy`/`Wait`/`Trywait`/`Timedwait`/`Post`) com `e9 <rel32>` apontando para um stub de backport fora da imagem.
  - **Ação feita:**
    1. Em `runner/runtime/src/runtime_prepare.c`: restauração automática em memória de entradas PLT sobrescritas por backport (`e9 ... cc*6` → `ff 25 <disp32>` apontando para seu slot GOT original) — sem precisar modificar nenhum arquivo no SD!
    2. Em `runner/hle/bb_switch_unity_hle.inc`: implementação completa de **ambas** as famílias `scePthreadSem*` (7 funções) e `posix_sem_*` (9 funções).

- **Run 7 (`5e58027`):** **PLT restore + `scePthreadSemInit` funcionaram de primeira!** `Il2cppUserAssemblies.prx` rodou 90 ms de inicialização (`scePthreadSemInit`, `memcpy`, `strlen`, funções faltantes caíram para **285**) e parou em `mqULNdimTn0` (`pthread_key_create` de `libScePosix`).
  - **Ação feita:** Adicionados todos os aliases POSIX (`libScePosix`): `pthread_key_*`, `pthread_rwlock_init`/`destroy`, `pthread_equal`, `pthread_getschedparam`/`setschedparam`, `pthread_cancel`/`setcancelstate`/`detach`, `sched_get_priority_max`/`min`, `open`/`close`/`read`/`write`/`lseek`, `chmod`/`fchmod`/`utimes`/`futimes`/`fsync`/`fcntl`/`unlink`/`ftruncate`.

- **Run 8 (`c5f4256`):** **MARCO 4!!** Todos os **4 módulos PRX** (`libc.prx`, `libSceFios2.prx`, `PS4Util.prx`, **`Il2cppUserAssemblies.prx`**) terminaram a inicialização retornando `0`, e o console **entrou no `eboot.bin` (`ENTER game at image +0x13550` — main do Unity Engine!)**!
  - O `eboot.bin` chamou `_init_env`, `atexit`, POSIX `open` (`wuCroIGjt2g`), `__error` e `scePthreadMutexDestroy`.
  - **Bug encontrado:** `wuCroIGjt2g` (`open` da `libScePosix`) estava ligado direto em `sce_open`, que retorna código Orbis (`0x800200xx`) em vez de `-1` + `*__error() = errno`.
  - **Ação feita:** Criados wrappers reais `posix_open` (com log dos primeiros 20 paths abertos), `posix_close`, `posix_read` e `posix_lseek` usando `posix_result(...)` em `bb_switch_file.c`, e adicionado log `GUEST EXIT` em `main.c`.

- **Run 9 (`405e71e`):** `eboot.bin` (Unity / `std::random_device`) tentou abrir `/dev/urandom` e recebeu `-ENOENT` (`FILE open /dev/urandom -> -2 [main]`), fazendo o C++ abortar logo no startup.
  - **Ação feita:** Adicionados dispositivos virtuais `/dev/urandom`, `/dev/random` (xorshift64*) e `/dev/null` em `runner/file/bb_switch_file.c`.

- **Run 10 (`0bf8a37`):** `/dev/urandom` funcionou 100% (`open -> 28673`, `read -> OK`, `close -> OK`)! O Unity avançou mais 46 ms dentro do `eboot.bin` e parou em `scePthreadOnce` (`14bOACANTBo`).
  - **Ação feita:** Implementado `scePthreadOnce` real em `runner/hle/bb_switch_unity_hle.inc` invocando o callback x86-64 do guest via `bb_switch_cpu_call(init_routine, 0, NULL)` com proteção thread-safe (`pthread_mutex_t` + `pthread_cond_t` + estados `0/1/2` do FreeBSD/PS4), além de `mpxAdqW7dKY` (`libkernel_cpumode_platform`).

### Infraestrutura — Auto-Updater GitHub no Launcher (Canais Beta e Official)
- Repositório `davidkalil10/SonS_of_Sparta_NX2` tornado público para permitir downloads diretos de GitHub Releases sem token.
- Criados `runner/launcher/bb_launcher_updater.h` e `runner/launcher/bb_launcher_updater.c`:
  - Substitui a aba `Online` do Bloodborne por **`Update`** no launcher (título rebrandado para **`Sons of Sparta NX2`**).
  - Suporta seleção de canal (**Beta** → tag `beta` / **Official** → `latest`), salva em `config.ini` (`update_channel`).
  - Baixa `version.txt` e `sons-of-sparta-nx2.nro` via HTTPS (`csrng` + `socketInitializeDefault` + `mbedTLS`), segue redirects 301/302 do GitHub, valida cabeçalho `NRO0` e tamanho >= 1 MiB antes de substituir o `.nro` atomicamente e relança o app via `envSetNextLoad`.
- Atualizado `.github/workflows/build.yml` com `softprops/action-gh-release@v2` para publicar automaticamente a release `beta` a cada push na `main` (e release oficial em tags `v*`).

- **Run 11 (`d6fe64b`):** `scePthreadOnce` funcionou de primeira! O Unity alocou mais 1 MiB de Direct Memory (`256 MiB`) e parou em `BHouLQzh0X0` (`sceKernelDirectMemoryQuery`).
  - **Ação feita:** Implementado `sceKernelDirectMemoryQuery` real em `runner/ps4mem/bb_switch_ps4mem.c` (varrendo `m->blocks[]` com suporte a `FIND_NEXT`), além de `sceKernelAvailableFlexibleMemorySize`, `sceKernelConfiguredFlexibleMemorySize`, `sceKernelAvailableDirectMemorySize` e `msync`.

- **Erro 4 (Auto-Updater: `Could not replace NRO on SD card`):** O download HTTPS (18,4 MB) + validação `NRO0` funcionaram de primeira, mas o Horizon OS mantém um handle aberto no `.nro` em execução enquanto `romfsInit()` está montado, impedindo `remove`/`rename`.
  - **Correção:** Adicionado `romfsExit()` antes de substituir `sons-of-sparta-nx2.nro` em `runner/launcher/bb_launcher_updater.c`.

### Próximos passos
1. Validar build no GitHub Actions com essas correções.
2. Montar a pasta final `CUSA57767/` (base A0100 + update A0101 5.05) para copiar ao SD do Switch 2.
3. Fazer o primeiro boot real no Switch 2 e inspecionar `logs/sos-diagnostic.log` (principalmente chamadas a `sceKernelLoadStartModule` para `libfmod.prx` / plugins Unity e eventuais NIDs faltantes de `libkernel`/`libScePosix`/`libkernel_unity`).


---

## Fase 4: Bring-up Real no Switch 2 (Runs 1–12) & Auto-Updater

Testes realizados no **Nintendo Switch 2** com **kaiHEN `20261201.1`** via Seedsow Lullaby (title override em *Split Fiction*, `9009 MiB` OverrideHeap, Vulkan 1.4 / NVK 26.2.2):

### Marcos superados
- **Crash pré-`main()` (`9be3699`):** `Common::FS::UserPaths` criava `sdmc:/switch/bloodborne-ounce/user` em construtor estático C++ antes do `main()`. Corrigido em `userAppInit()` definindo `BB_GPU_USER_DIR` para `sdmc:/switch/sons-of-sparta-nx2/user`.
- **Suffix-agnostic NID matching (`eb7d10e`):** criado `bb_nid_eq()` ignorando sufixos `#<Lib>#<Mod>` em todos os módulos HLE.
- **SSE4.2 / AVX `PCMP*STR*` no `bbcpu` (`d96e123`):** implementadas todas as 8 variantes (`PCMPISTRI`, `VPCMPISTRI`, `PCMPISTRM`, `VPCMPISTRM`, `PCMPESTRI`, `VPCMPESTRI`, `PCMPESTRM`, `VPCMPESTRM`) em `runner/bbcpu/src/cpu/interp_vec.c`.
- **Restauração automática de stubs PLT do backport 5.05 (`5e58027`):** `Il2cppUserAssemblies.prx` possuía 6 slots PLT sobrescritos por `e9 ... cc*6` apontando para fora da imagem; `runtime_prepare.c` agora os restaura automaticamente em memória para `ff 25 <GOT>`.
- **HLE Unity / POSIX / Kernel (`bb_switch_unity_hle.inc`, `bb_switch_file.c`, `bb_switch_ps4mem.c`):**
  - Hooks de startup do `libc.prx` (`_sceKernelSetThreadDtors`, Atexit, ASan stubs, `sceLibcHeapGetTraceInfo`), `libSceDiscMap`, `scePthreadKey*` (TLS), `scePthreadOnce`, `EventFlags`, `scePthreadSem*` + `posix_sem_*`, aliases `libScePosix`, TSC/UUID/SystemService/UserService.
  - Wrappers POSIX `open`/`close`/`read`/`lseek` e dispositivos virtuais `/dev/urandom`, `/dev/random`, `/dev/null`.
  - `sceKernelDirectMemoryQuery`, `AvailableDirectMemorySize`, `AvailableFlexibleMemorySize`, `ConfiguredFlexibleMemorySize` e `msync`.
- **Auto-Updater GitHub no Launcher (`7d7bd95`, `d6fe64b`, `634ebcd`):**
  - Rebrand completo do launcher para **Sons of Sparta NX2** e página **Update** com canais **Beta** (release `beta`) e **Official** (`latest`).
  - Download HTTPS via `mbedTLS` + `csrng` + validação `NRO0` + `romfsExit()` antes de substituir o `.nro` no SD e reiniciar via `envSetNextLoad`.

### Marco Histórico — Run 12
No Run 12, **todos os 4 módulos linkados (`libc.prx`, `libSceFios2.prx`, `PS4Util.prx`, `Il2cppUserAssemblies.prx`) retornaram `0`**, o jogo entrou no `eboot.bin` (`+0x13550`), inicializou o **FIOS2** (`SDK 0x12508001`), criou as threads `SceFiosCallback`, `SceFiosIO` e `SceFiosIO /`, imprimiu o banner real da **Unity Engine** (`LAUNCHER CONTROL`), abriu e leu `/app0/media/boot.config`, e parou exatamente em `sceKernelLoadStartModule` (`wzvqT4UqKX8`).

### Próximo passo — Carga Dinâmica de Módulos (`sceKernelLoadStartModule` / `sceKernelDlsym`)
- Implementada a tabela de exports dos módulos pré-linkados em `BbBoot` (`runtime_prepare.h` / `runtime_prepare.c`) com cálculo nativo de PS4 NID (SHA-1 + salt PS4) em `bb_switch_unity_hle.inc`.
- `sceKernelLoadStartModule` (`wzvqT4UqKX8`) resolve módulos já linkados (`PS4Util.prx`, `Il2cppUserAssemblies.prx`, `libc.prx`, `libSceFios2.prx`, case-insensitive) e registra em log qualquer PRX adicional solicitado pela Unity.
- `sceKernelDlsym` (`LwG8g3niqwA`) resolve símbolos pelo NID diretamente na imagem guest e `sceKernelStopUnloadModule` (`QKd0qM58Qes`) retorna sucesso.


### Marcos dos Runs 13–21 — IL2CPP inicializando!
- **Auto-Updater validado no Switch 2:** atualização OTA via canal `beta` do GitHub (download HTTPS + `romfsExit()` + substituição atômica + reinício) funcionando 100%.
- **Memória Virtual Unity (`f2842af`):** `bb_switch_ps4mem.c` passou a suportar commits `MAP_FIXED` em qualquer endereço não-aliasado da faixa `direct` com divisão automática (`carve_reserved`) de regiões `REGION_RESERVED` maiores. Zero recusas de memória — todos os pools da Unity (incluindo **1920 MiB GPU Garlic**) alocados com sucesso.
- **Semáforos `sem_t` inline do FreeBSD/PS4 (`e8f9d70`):** corrigido `scePthreadSemInit` (aceitando `flag != 0`) e adicionado registro lazy por `guest_addr` para structs `sem_t` inline (`SEM_MAGIC = 0xffff736d`), desbloqueando todas as 5 threads `AssetGarbageCollectorHelper` + `SceFiosZlib0`/`SceFiosZlib1`.
- **IL2CPP (`libil2cpp`) no Run 21:** `sceUserServiceInitialize`, `sceSysmoduleLoadModule`, `sceAppContentInitialize` e `sceCommonDialogInitialize` concluídos; o runtime IL2CPP abriu `/app0/Media/Metadata/global-metadata.dat` (19,39 MiB) e pediu `mmap` (`BPE9s9vQQXo`).
- **`mmap` / `munmap`:** implementados em `bb_switch_ps4mem.c` (usando memória flexível guest + `bb_switch_file_pread` em `bb_switch_file.c` para mapeamentos file-backed).
- **Deadlock do BoehmGC Stop-The-World (Runs 23–26):** `PS4Util.prx` (`J3edELK4FvM`) usa `sceKernelRaiseException` (`il03nluKfMk`) para disparar `GC_suspend_handler` em outras threads durante `GC_stop_world()`. Como nosso stub retornava `0` sem disparar o handler, `Il2cppUserAssemblies.prx` incrementava `n_suspended` e ficava travado eternamente em `sceKernelWaitSema(SuspendSemaphore)` enquanto a `main` aguardava em `scePthreadSemWait`. Analisando o código de máquina em `+0x1275c`, `GC_stop_world` testa explicitamente `0x80020003` (`SCE_KERNEL_ERROR_ESRCH`) e pula o incremento de `n_suspended` — alterado `sceKernelRaiseException` para retornar `0x80020003` (temporário para bring-up até implementar suspensão cooperativa se necessário).

### Marco Histórico — Run 28: Primeiro Frame + GNM/VideoOut 1920×1080!
- Todos os **16 `Background Job.Worker`**, `BatchDeleteObjects`, `Loading.AsyncRead` e `Submit Done Thread` iniciados.
- `RuntimeInitializeOnLoads.json`, `ScriptingAssemblies.json` e `globalgamemanagers` abertos e lidos!
- **`sceVideoOutOpen` + `RegisterBuffers` (3 buffers 1920×1080 `A8R8G8B8Srgb`) + `sceVideoOutSubmitFlip` + `present: queue present` (`Loading screen: ended at the game's first frame`)** executados no Vulkan 1.4 / NVK!
- `scePadInit` e `sceGnmGetTheTessellationFactorRingBufferBaseAddress` concluídos, seguido de um fault nativo ainda sem dump porque `crash_report.c` apontava para `/switch/bloodborne-ounce/logs/`.
- Corrigido o caminho do crash dump para `/switch/sons-of-sparta-nx2/logs/sos-fault-NNN.txt` e atualizado o autor NACP para **David Kalil**.
