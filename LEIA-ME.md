# Ben 10 UA

Port experimental de Ben 10 Ultimate Alien: Cosmic Destruction para Windows x64, baseado no disco BLUS30663. Abra `Ben 10 UA\Ben 10 UA.exe` para ajustar os gráficos antes de clicar em **Jogar**. Na primeira abertura, o lançador seleciona texturas com filtragem de até 16×, FXAA de qualidade máxima, pós-processamento **Moderno** e saída 1080p reconstruída a partir do render em 720p. As escolhas são reaplicadas nas próximas sessões. O jogo apresenta os quadros com VSync desligado.

Em **Antisserrilhamento**, o **SSAA 1,5×** e o **SSAA 2×** aumentam a resolução do render antes de reduzir o quadro para a saída selecionada. Em 720p, eles renderizam a 1920 × 1080 e 2560 × 1440, respectivamente. Os modos SSAA aumentam a carga da GPU.

## Pastas em uso

| Caminho | Conteúdo |
| --- | --- |
| `Ben 10 UA\Ben 10 UA.exe` | Lançador e painel gráfico |
| `Ben 10 UA\runtime` | Motor do port e cópias locais dos arquivos necessários do disco e do firmware |
| `Ben 10 UA\graficos.ini` | Preferências de textura, antisserrilhamento, pós-processamento e saída de vídeo |
| `Ben 10 UA\dados` | Progresso da campanha |
| `Ben 10 UA\dados-cheats` | Progresso do perfil de teste |
| `Ben 10 UA\sessoes` | Logs das sessões |
| `Ben10_Port` e `ps3recomp` | Fontes do port, código PPU gerado e runtime |
| `Ben10_Workspace\tools` | Compiladores e ferramentas locais |
| `Ben10_Workspace\evidencias` | Capturas e registros de diagnóstico |

## Área de trabalho no Windows

Na raiz do projeto, execute as ações necessárias pelo PowerShell. Todas funcionam sem abrir o jogo.

| Ação | Comando | Saída |
| --- | --- | --- |
| Conferir ferramentas e arquivos | `& .\Ferramentas\ben10-workspace.ps1 -Action Check` | Caminhos e versões |
| Configurar CMake e Ninja | `& .\Ferramentas\ben10-workspace.ps1 -Action Configure` | `Ben10_Workspace\build` |
| Compilar o candidato | `& .\Ferramentas\ben10-workspace.ps1 -Action Build` | `Ben10_Workspace\build\Ben10Candidate.exe` |
| Instalar o candidato e o lançador | `& .\Ferramentas\instalar-ben10-ua.ps1` | `Ben 10 UA\Ben 10 UA.exe` |
| Conferir segmentos e imports do ELF | `& .\Ferramentas\ben10-workspace.ps1 -Action InspectElf` | `Ben10_Workspace\elf` |
| Importar o ELF no Ghidra | `& .\Ferramentas\ben10-workspace.ps1 -Action ImportGhidra` | Projeto local de PPU em `Ben10_Workspace\ghidra` |
| Descompilar a rotina de entrada | `& .\Ferramentas\ben10-workspace.ps1 -Action InspectFunction -Address 0x000DF76C` | Pseudocódigo em `Ben10_Workspace\ghidra` |
| Testar o harness Rust | `& .\Ferramentas\ben10-workspace.ps1 -Action TestRust` | Testes do leitor de capturas |
| Inspecionar uma captura RSX | `& .\Ferramentas\ben10-workspace.ps1 -Action InspectFrame -Capture '<rsxcap/frame_NN>'` | Pixels não pretos e hash RGB de cada superfície |
| Medir a cadência de uma fase | `& .\Ferramentas\ben10-workspace.ps1 -Action AnalyzePacing -Trace '<present.csv>' -MinimumDraws 920` | P50, P95 e P99 entre flips consecutivos, tempo de render e volume de vértices e índices |

A compilação usa o Clang 23.1.4 portátil, o SDK de Windows do Visual Studio Build Tools e Ninja. O primeiro build integral leva mais tempo por causa das fontes PPU geradas em `Ben10_Port\recompiled`. O perfil `Release` mantém `/Od` para o C++ da linha de base. Use a mesma configuração nos dois lados de uma comparação de desempenho.

Na primeira instalação, o script usa a cópia local de `PS3_GAME`, `EBOOT.elf` e `Jogar\firmware`. Informe `-DiscRoot`, `-EbootPath` ou `-FirmwareRoot` se esses arquivos estiverem em outros caminhos. Um build em outra pasta pode ser escolhido com `-RuntimePath`. As atualizações reaproveitam os dados e as preferências que já estiverem na pasta `Ben 10 UA`.

A importação do Ghidra usa PowerPC big-endian, instruções de 64 bits e endereços guest de 32 bits. `InspectFunction` recebe o endereço inicial de uma função. Com o ELF recém-importado, ele desassembla a rotina sob demanda, sem salvar alterações no projeto Ghidra. O fluxo roda localmente usando o Ghidra 12.2 com Temurin 25. [Ghidra Headless](https://github.com/NationalSecurityAgency/ghidra/blob/Ghidra_12.2_build/Ghidra/RuntimeScripts/support/analyzeHeadlessREADME.md)

## Referências de teste

- **Port Windows** — clique em **Jogar** no painel gráfico para abrir com as vinhetas. `--check` verifica os caminhos do lançador.

Marque **Perfil de cheats** no lançador ou use o argumento `--cheats` para testar em um perfil separado. Durante a fase, pressione Start, escolha **Cheats** e digite `levels` para liberar a seleção de fases. `classic` libera o Quatro Braços na edição PS3, `upgrade` maximiza as melhorias, `cash` acrescenta 1 milhão de DNA, e `health` e `energy` ativam a regeneração. Os cheats desabilitam os troféus no perfil em que são usados.
- **PS3 original** — RPCS3 `0.0.43-20372-e53ac18f` em `E:\Muita_Coisa\rpcs3-v0.0.43-20372-e53ac18f_win64_msvc\rpcs3.exe`. Registre o ponto do jogo e a sequência de input em cada comparação.
- **Cadência do port** — `GCM_PRESENT_TRACE` aceita o caminho de um CSV com os lotes RSX, os retornos de `Present` e o tempo de espera por fences. Para medir a cadência no monitor, o PresentMon 2.6.0 em `Ben10_Workspace\tools` usa captura ETW com a janela do jogo visível e acesso de administrador ou do grupo Performance Log Users. [PresentMon Console](https://github.com/GameTechDev/PresentMon/blob/v2.6.0/README-ConsoleApplication.md)

O lançador aceita `PS3_VFS_ROOT` apontando para a pasta que contém `PS3_GAME`. A instalação local, o disco, o firmware, as fontes geradas a partir do jogo, os saves e as capturas ficam fora do Git.

O roteiro de compatibilidade e migração está em [Port nativo em Rust](Ben10_Port/PORT-NATIVO.md).

## Captura do HUD no RenderDoc

Use os frames disponibilizados pelo capturador RSX integrado:

1. Execute `Ben 10 UA.exe` com `--pular-vinhetas`, `RSX_CAP=1:1:1` e `RSX_CAP_DIR` apontando para `Ben 10 UA\sessoes\hud-menu\rsxcap`.
2. Na primeira fase, repita o lançamento com `RSX_CAP=1:1:1` e `RSX_CAP_DIR` apontando para `Ben 10 UA\sessoes\hud-fase\rsxcap`.
3. Abra o mesmo processo no RenderDoc e capture o frame enquanto a barra de vida/estamina estiver visível.
4. Abra `frame_00\manifest.txt` em cada sessão e procure os draws com blend habilitado, texturas de UI e os últimos draws do frame.
5. Compare o draw da HUD entre menu e fase: render target, blend, SRV, scissor e PSO depth. O primeiro aspecto diferente é o candidato inicial ao bug.
