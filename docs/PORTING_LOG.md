# Porting Log — God of War: Sons of Sparta (PS4) → Nintendo Switch 2

Registro técnico contínuo de decisões, descobertas, erros, acertos e próximos passos do projeto `Sons_of_Sparta_NX2`.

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
- Repositório `davidkalil10/Sons_of_Sparta_NX2` tornado público para permitir downloads diretos de GitHub Releases sem token.
- Criados `runner/launcher/bb_launcher_updater.h` e `runner/launcher/bb_launcher_updater.c`:
  - Substitui a aba `Online` do Bloodborne por **`Update`** no launcher (título rebrandado para **`Sons of Sparta NX2`**).
  - Suporta seleção de canal (**Beta** → tag `beta` / **Official** → `latest`), salva em `config.ini` (`update_channel`).
  - Baixa `version.txt` e `sons-of-sparta-nx2.nro` via HTTPS (`csrng` + `socketInitializeDefault` + `mbedTLS`), segue redirects 301/302 do GitHub, valida cabeçalho `NRO0` e tamanho >= 1 MiB antes de substituir o `.nro` atomicamente e relança o app via `envSetNextLoad`.
- Atualizado `.github/workflows/build.yml` com `softprops/action-gh-release@v2` para publicar automaticamente a release `beta` a cada push na `main` (e release oficial em tags `v*`).

- **Run 11 (`d6fe64b`):** `scePthreadOnce` funcionou de primeira! O Unity alocou mais 1 MiB de Direct Memory (`256 MiB`) e parou em `BHouLQzh0X0` (`sceKernelDirectMemoryQuery`).
  - **Ação feita:** Implementado `sceKernelDirectMemoryQuery` real em `runner/ps4mem/bb_switch_ps4mem.c` (varrendo `m->blocks[]` com suporte a `FIND_NEXT`), além de `sceKernelAvailableFlexibleMemorySize`, `sceKernelConfiguredFlexibleMemorySize`, `sceKernelAvailableDirectMemorySize` e `msync`.

- **Erro 4 (Auto-Updater: `Could not replace NRO on SD card`):** O download HTTPS (18,4 MB) + validação `NRO0` funcionaram de primeira, mas o Horizon OS mantém um handle aberto no `.nro` em execução enquanto `romfsInit()` está montado, impedindo `remove`/`rename`.
  - **Correção:** Adicionado `romfsExit()` antes de substituir `sons-of-sparta-nx2.nro` em `runner/launcher/bb_launcher_updater.c`.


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
- Corrigido o caminho do crash dump para `/switch/sons-of-sparta-nx2/logs/sos-fault-NNN.txt` e atualizado o autor NACP para **David Kalil** (`4188294`), além do ícone homebrew original 256×256 (`release/icon.jpg`, `bfde5ea`).

---

## 2026-12-09 / 2026-12-10 — Runs 29–48: Caça ao Crash Pós-GNM, `bbcpu` JIT/SIMD e Primeiro Render Real!

### Descoberta Crítica no `bbcpu` ARM64 JIT (`3366b74`)
- Após o primeiro frame GNM (Run 28), o jogo fechava silenciosamente logo depois que o contador de FPS aparecia na tela.
- Usando rastreamento de blocos JIT + modo interpretador seletivo (`fa98a5a`, `02f0b29`, `699b10a`, `1454fd8`), isolamos o crash exato no emissor ARM64 do `bbcpu`:
  - **Bug:** o patching de desvio condicional `jp`/`jnp` gravava diretamente no ponteiro RX em vez de passar pela janela de escrita `a64_w()` usada no mapeamento RO do kaiHEN no Switch 2 — disparando um data abort instantâneo assim que o Unity compilava um bloco com `jp`/`jnp`.
  - **Correção (`3366b74`):** corrigido o patch de `jp`/`jnp` em `runner/bbcpu` para escrever via `a64_w()`.

### Instruções x86-64 Vetoriais (SSSE3 / SSE4.1 / AVX1) no `bbcpu`
- Com o JIT estabilizado, a Unity 2022 LTS / IL2CPP passou a exercitar instruções SIMD que ainda não existiam no interpretador vetorial (`runner/bbcpu/src/cpu/interp_vec.c`):
  - `VTESTPD` (`3c4564d`)
  - `(V)PMOVSXBQ/WQ` e `(V)PMOVZXBQ/WQ` (`7cd9b82`)
  - `(V)PHMINPOSUW` e varredura completa das instruções SSSE3 / SSE4.1 / AVX1 restantes (`ef6a066`)

### Novos Subsistemas HLE de Kernel / Runtime / Periféricos (Runs 37–47)
- **`libSceRtc` (`8c0f5a6`):** exportado `sceRtcGetCurrentTick` (`18B2NS1y9UU`) e demais helpers de relógio.
- **FreeBSD/PS4 `_umtx_op` (`66f8360`):** implementado `04AjkP0jO9U` sobre futex nativo do Horizon OS (usado pelo `libc.prx` / Unity C++ runtime).
- **`pthread_testcancel` (`f451198`):** exportados `pthread_testcancel` (`nYBrkGDqxh8`), `scePthreadTestcancel` e `yield`.
- **Unwind real via `PT_GNU_EH_FRAME` (`1e9aefe`):** `sceKernelGetModuleInfoForUnwind` agora preenche os endereços reais das tabelas `PT_GNU_EH_FRAME` dos módulos linkados, permitindo que exceções C++ do IL2CPP / Unity façam stack unwind limpo sem abortar.
- **Periféricos, Save e NP (`cc768c6`, `4fe930b`, `5de7b7e`):** `scePadRead`, `scePadSetLightBar` e helpers de `libScePad`, stubs de `libSceMove` e periféricos opcionais PS4 da Unity, `sceNpGetAccountIdA`, `SaveDataMemory2`, `AppContent`, `SystemService` e `AvPlayer` Ex.

### MARCO HISTÓRICO — Run 48 (`0.1.0-beta.59`, `ef6a066`): Primeiro Render Visual Real no Switch 2!
- O jogo inicializou **sem nenhum crash** e renderizou o logo real da **Sony Interactive Entertainment** em 1920×1080 via **Vulkan 1.4 / OunceVK (NVK)**!
- Depois do logo, o jogo ficou em tela preta mantendo ~15 FPS contínuos. A análise do `sos-diagnostic.log` revelou **duas causas exatas**:
  1. **Plugins nativos Unity não pré-linkados:** após carregar `level1`/`sharedassets1`, a Unity tentou abrir `Media/Plugins/UnityNpToolkit2.prx`, `libfmod.prx`, `libfmodstudio.prx`, `libresonanceaudio.prx`, `SaveData.prx`, `CommonDialog.prx` e `lib_burst_generated.prx` via `sceKernelLoadStartModule` — todos retornavam `ENOENT` em loop por frame.
     - **Descoberta:** o próprio dump do jogo traz `sce_module/libSceNpToolkit2.prx` (830 KiB, 2727 exports), que resolve **todos os 418 imports** de `libSceNpToolkit2` do `UnityNpToolkit2.prx` nativamente quando pré-linkado antes dele!
  2. **Gargalo de `fsync` síncrono (15 FPS):** `hle_log()` em `main.c` chamava `fsync(log_fd)` no cartão SD em **toda** linha de log HLE, e `sos_kernel_load_start_module`/`sos_kernel_dlsym` logavam a cada chamada — consumindo **88–93% da CPU** só em `fsync` no SD enquanto o jogo + Vulkan consumiam apenas **~7%** de um único núcleo!

### Correções Aplicadas na `0.1.0-beta.60` (`51ca183`)
- **Pré-linkagem completa dos 12 PRXs (`runner/runtime/src/runtime_prepare.c`):** adicionados `sce_module/libSceNpToolkit2.prx` e todos os 7 PRXs de `Media/Plugins/` em ordem de dependência.
- **Módulos TLS 8 → 32 (`runner/hle/bb_switch_hle.h`, `bb_switch_hle.c`):** expandido `tls[]` e `tls_blocks[]` para comportar todos os 12 módulos pré-linkados com `PT_TLS`.
- **Áudio FMOD real (`runner/audio/bb_switch_audio.c`):** implementado `sceAudioOutOutputs` (`w3PdaSTSwGE`) sobre `audio_output` (`audren` do Switch 2).
- **SaveData2 & Sysmodule (`runner/file/bb_switch_savedata.inc`, `runner/hle/bb_switch_hle.c`):** implementado `sceSaveDataInitialize3`, `sceSaveDataMount2`, `GetMountInfo`, `GetParam`, `LoadIcon`, `UmountWithBackup`, `GetProgress`, `CheckBackupData`; `libSceSysmodule` aceitando os módulos de diálogo/save/NP/audio3d; `libSceNetCtlForNpToolkit` ligado ao `netctl`.
- **Diálogos PS4 + Stubs Offline NpToolkit2/Audio3d (`runner/hle/bb_switch_unity_hle.inc`):** máquina de estados (`NONE` → `FINISHED`) para `MsgDialog`, `ErrorDialog`, `SaveDataDialog`, `SigninDialog`, `WebBrowserDialog`, além de todos os imports faltantes de `libfmod.prx`, `UnityNpToolkit2.prx` e `libSceNpToolkit2.prx`.
- **Fim do gargalo de FPS (`runner/bootrun/source/main.c`, `bb_switch_unity_hle.inc`):** `hle_log()` agora só faz `fsync` em `STOP`/`FAIL` (restante drenado assincronamente a cada 50 ms) e logs de `DYNLIB` receberam rate-limit.

---

## 2026-12-10 — `0.1.0-beta.61` a `0.1.0-beta.77`: Vídeo Intro (`AvPlayer`), Layout de Memória 2×2 GiB e PRIMEIRO BOOT IN-GAME (Tela Título + Menu + Save + Dublagem + Cutscene Inicial)!

### Plugins Unity, SaveData2, Net/NP e ABI de Relógio (`e00f95c` – `a2211c3`)
- **Inicialização adiada de `UnityNpToolkit2.prx` (`e00f95c`):** o `module_start` do `UnityNpToolkit2.prx` passou a rodar apenas quando a Unity chama `sceKernelLoadStartModule` (depois do setup do `NpToolkit2`), eliminando falhas de ordem de inicialização. Atualizada também a grafia do repositório para `Sons_of_Sparta_NX2`.
- **`SaveDataMount2` e `sceNetInitParam` (`e0877f9`, `d353faa`):** corrigido o cálculo de `span` em `SaveDataMount2`, roteado `sceNetInitParam` com auto-init de rede ao carregar `NpToolkit2`, persistido `bbcpu_fatal` em `sos-diagnostic.log` e corrigida a ABI de 5 argumentos de `sceKernelConvertUtcToLocaltime` / `sceKernelConvertLocaltimeToUtc` (`bbad3f9`), além de `sceAppContentDownloadDataGetAvailableSpaceKb` (`a2211c3`).

### Desbloqueio do Vídeo de Introdução (`AvPlayer` + `VIDEODEC2`) (`c5a348c` – `9550651`)
- Após o logo da Sony, o jogo congelava em tela preta porque `Unity PS4VideoMedia` carregava `SCE_SYSMODULE_AV_PLAYER` (`0xa5`) e `SCE_SYSMODULE_VIDEODEC2` (`0xcf`) e aguardava streams de vídeo no `AvPlayer`.
- **Correção (`c5a348c`, `aab3f3b`, `9550651`):** habilitados os dois sysmodules e atualizado `runner/avplayer/bb_switch_avplayer.c` para reportar 1 stream sintético `1920×1080` com ciclo completo `PLAY → STOP`, fazendo a Unity encerrar o vídeo de introdução limpo e avançar para o carregamento das cenas principais (`level7`, `level8`).

### Rebalanceamento de Memória para Janelas GPU Exatas de 2×2 GiB (`022d761`, `955bc8b`)
- Ao carregar `sharedassets4.assets.resS` e `level7`/`level8`, o layout inicial sofria OOM ou cruzava fronteiras de janela de importação Vulkan.
- **Correção (`955bc8b`):** layout calibrado em `runner/memory/guest_memory.h` e `runner/ps4mem/bb_switch_ps4mem.c` para:
  - `BB_PS4MEM_LOW_BYTES = 384 MiB`
  - `BB_PS4MEM_DIRECT_BYTES = 4096 MiB` (alinhado exatamente a 2 janelas GPU de 2 GiB)
  - `BB_PS4MEM_FLEX_BYTES = 384 MiB`
  - Total guest = `4864 MiB`, deixando `4142 MiB` para o heap host (~830–870 MiB livres durante gameplay + ~983 MiB livres na região `big-alloc`).

### MARCO HISTÓRICO — `0.1.0-beta.77` (`61c7263`): TELA TÍTULO, MENU, SAVE, DUBLAGEM E CUTSCENE INICIAL NO SWITCH 2!
- **Foto real registrada no hardware:** [docs/images/title-screen-switch2.jpg](images/title-screen-switch2.jpg) (**40 fps / 25.0 ms** na tela título `"GOD OF WAR: SONS OF SPARTA — PRESS ANY BUTTON TO START"`).
- **Run 1 (`sos-diagnostic-129.log`, 292,24s — quase 5 minutos contínuos):**
  - Avançou pelo logo da Sony e vídeo intro até a **Tela Título** e **Menu Principal**.
  - Navegação de menu, início de **New Game** e gravação real de saves (`GOWSOSSAVE0/GoW_SoS0.dat` e `GOWSOSSAVE999/GoW_SoS999.dat` com `SUCCESS`).
  - **Áudio FMOD + ATRAC9 (`AJM`) funcionando em tempo real** (`94 buffers/s, 100% of real time, 0 underruns` inclusive na porta 17 `PADSPK`), carregando e tocando os bancos `DialogueLOC_en-US`, `Laconia`, `River`, `Young K`, `UI` e `ControllerVibration`.
  - Rodou toda a **cutscene de abertura** e só crashou na transição para o **primeiro combate** (`435.165` blocos JIT, `1592 MiB` de memória direta usada).
- **Runs 2 e 3 (`sos-diagnostic-130.log` em 214s / `level8`, `sos-diagnostic.log` em 160s / `level7`):** o mesmo binário crashou em pontos diferentes durante carregamentos pesados, com ~830 MiB livres de heap e sem nenhum erro do driver Vulkan — provando que se tratava de uma **condição de corrida (race condition) multithread**, e não de OOM ou import faltante.
- **Observação de clock no Switch 2:** fora do carregador, o console reduziu o clock efetivo da CPU de **1697 MHz para 848 MHz** (metade do desempenho), dobrando o tempo de boot.

---

## 2026-12-10 — `0.1.0-beta.78` a `0.1.0-beta.80`: Correção de Races de Concorrência, 60 FPS no Loading e Unificação do Log

### `0.1.0-beta.78` (`33a4a6d`) — Correção de Use-After-Free em `SosSem`/`SosEventFlag` e Fim do Gargalo `HOT_TRACE2`
- **`SosSem` e `SosEventFlag` (`runner/hle/bb_switch_unity_hle.inc`):** corrigida uma corrida crítica em que `sos_posix_sem_destroy()` liberava o slot do pool antes de destruir `pthread_mutex`/`pthread_cond` e `sos_posix_sem_init()` publicava o slot antes da inicialização — causando destruição de mutex/condvar ativos de outra thread sob carga de carregamento de cenas. Ambos os pools agora usam refcount atômico (`refs`), alocação round-robin e mutex/condvar permanentes sem `destroy`/`free` em uso, além de clamp contra overflow de `int64_t` em `sos_umtx_timeout_ns` e saída limpa em erros de `pthread_cond_timedwait`.
- **Desempenho (`runner/bootrun/source/main.c`, `crash_report.c`, `runtime_ajm.c`):** removido o rastreador temporário `HOT_TRACE2` + `fsync()` por linha e o spam de `fflush(stderr)` no `AJM`. Resultado imediato nos testes da `beta.78`: boot ~25% mais rápido e loading subindo para **60.0 fps** mesmo a 848 MHz na bateria.

### `0.1.0-beta.80` (`043901c`, `5c92561`) — Bug do `freopen("early-stderr.log")` e Rastreio do Boehm GC
- **Causa descoberta para os crashes silenciosos sem `bbgpu FATAL:` nos logs:** um `freopen(BB_DIR "/early-stderr.log", "w", stderr)` remanescente do início do bring-up em `userAppInit()` (`runner/bootrun/source/main.c`) trocava `stderr` para um descritor `sdmc:` direto sem buffer (`_IONBF`) fora do `STDERR_FILENO` (fd 2). Com isso:
  1. `log_route(STDERR_FILENO)` não interceptava `stderr`, fazendo 20+ threads escreverem concorrentemente e sem lock em `early-stderr.log` (corrompendo o arquivo com lixo binário em `beta.77` e `beta.78`).
  2. O `fsync(2)` dentro de `last_words()` (`__wrap_abort`/`__wrap__exit`/`__wrap_svcBreak`) sincronizava o fd errado, perdendo mensagens fatais antes do encerramento do processo.
- **Correção (`043901c`, `5c92561`):** removido `freopen("early-stderr.log")` e o antigo `boot_trace`, restaurando 100% do `stderr` para o ring buffer protegido de `sos-diagnostic.log` (com `fsync` automático em `bbgpu FATAL:`, `Process end:` e `STOP `).
- **Instrumentação do Boehm GC (`GC_EXC:`):** adicionado log leve em `sceKernelInstallExceptionHandler` (`WkwEd3N7w0Y`) e `sceKernelRaiseException` (`il03nluKfMk`) para monitorar se o coletor de lixo sem suspensão de threads (`ESRCH`) é a origem de eventuais crashes restantes durante carregamento/transições de cena.

### MARCO HISTÓRICO — **`v0.1.0`** (Primeira Release Oficial Jogável!)
- Testado no Nintendo Switch 2 com a base da `0.1.0-beta.80`: o jogo **bootou limpo, chegou in-game, passou pela cutscene e pelo primeiro combate sem crashar**, com gameplay estável (~25 FPS in-game, ~40 FPS na tela título, ~60 FPS no loading).
- Publicada a primeira release oficial **`v0.1.0`** (disponível também no canal **Update → Official** do launcher no Switch 2).

---

## 2026-12-10 — **`v0.1.1`** (`d947acf`): Correção do Crash no Menu (`-`) e Emulação do Touchpad do PS4 via Touchscreen do Switch 2

### Causa do crash ao apertar `-` in-game (13,5 min de gameplay na `v0.1.0`)
- Graças à unificação do `stderr` da `v0.1.0`, o crash ao apertar `-` foi capturado exatamente no log (`sos-diagnostic.log` em `[809.006]`):
  - `Compiling fs shader 0x436245da7f6741c2 (permutation)`
  - `export.cpp:25 NumberFormatCompressed: Unreachable code! Unimplemented compressed export format 1` → `_Exit(23)`.
- Ao abrir o menu/mapa do touchpad, a Unity compilou uma permutação do shader com instrução `EXP COMPR=1` enquanto `SPI_SHADER_COL_FORMAT` estava em `R_32 (1)` (comum em passes de máscara/UI de 1 canal).
- **Correção (`renderer/shadps4/shader_recompiler/frontend/translate/export.cpp`):**
  - `NumberFormatCompressed()` passou a fazer fallback seguro para o formato 2×16 correspondente ao `num_format` do buffer (`Float`/`Unorm`/`Snorm`/`Uint`/`Sint`) em vez de abortar com `UNREACHABLE_MSG`.
  - `MaskFromExportFormat()` e `ExportDepth()` também receberam tratamento seguro contra formatos mistos ou `Zero`.

### Suporte à Barrinha Touch do DualShock 4 via Tela Touch do Switch 2
- Implementado em `runner/pad/bb_switch_pad.h`, `runner/pad/bb_switch_pad.c` e `runner/pad/bb_switch_pad_switch.c`:
  - `hidInitializeTouchScreen()` + `hidGetTouchScreenStates()` lendo até **2 dedos simultâneos** da tela touch do Switch 2 (`1280×720`) e mapeando para o touchpad do DualShock 4 (`1920×943`) com IDs estáveis por dedo (`1..126`) para suportar toques, swipes e gestos.
  - **`-` (Minus)** continua acionando o clique do touchpad (`BB_PS4_BUTTON_TOUCHPAD`); sem dedo na tela clica no lado esquerdo `(480, 471)`, e com dedo na tela usa a posição exata do toque (permitindo clique esquerdo ou direito).
  - Testado e confirmado no Switch 2 (`0.1.0-beta.83`) — bug do `-` resolvido! Publicada a release oficial **`v0.1.1`**.

### Próximos Passos
1. Otimização de desempenho para elevar o FPS in-game (~20–25 FPS → 60 FPS): no log da `v0.1.0`, o gargalo confirmado foi `CPU main: 98%` com apenas `3%` em chamadas de host (95% código x86-64 → ARM64 via JIT puro).
2. Avaliar recompilação estática AOT (`bbrecomp`) para eliminar o overhead do JIT em gameplay, e limpar opções herdadas do Bloodborne no launcher/`config.ini`.
3. Monitorar `GC_EXC:` em sessões longas e implementar suspensão cooperativa para `sceKernelRaiseException` (`GC_stop_world`) caso surja instabilidade após muitas transições de cena.
4. Limpar logs temporários remanescentes (`MEMORY: blk/reg`, `SAVEDATA`, `GC_EXC`).
