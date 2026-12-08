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

### Próximos passos (aguardando dump `CUSA57767`)
1. Validar o primeiro build no **GitHub Actions** (garantir que `sons-of-sparta-nx2.nro` compila sem erros e passa no `check-nro.py`).
2. Assim que o dump descriptografado de *Sons of Sparta* (`CUSA57767`) estiver em `D:\Outros projetos\SoS PS4\`:
   - Inspecionar `eboot.bin` e listar todos os arquivos em `sce_module/`.
   - Extrair todas as bibliotecas/NIDs importados (`imports.py`) e cruzar com `runner/hle/bb_switch_hle.c` para identificar cada função `libSce*` faltante (principalmente chamadas típicas de Unity PS4).
   - Adicionar suporte no `bb_boot_link` a quaisquer PRXs extras que o jogo carregue.
   - Fazer o primeiro teste de boot no Switch 2 e analisar `sos-diagnostic.log`.
