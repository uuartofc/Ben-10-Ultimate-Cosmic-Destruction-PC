# Port nativo para Windows x64

## Recuperação da versão jogável

O lançador usa o binário de `evidencias/fidelidade/front-face-fix` restaurado em `Ben10_Workspace/build`. Em `evidencias/regressao-copilot/anterior`, o replay passou pelo menu, cutscene, tutorial e corrida no corredor. `audio-menu.csv` mede o PCM do mixer antes do mute de teste. Entre os segundos 27 e 32 do PCM, mais de 99,9% das amostras ultrapassaram a amplitude absoluta de 0,00001. O teste automático pulou as vinhetas e manteve o dispositivo de saída silenciado.

As opções `UseViewport` e `UsePsoCache` definem as macros no objeto que compila `rsx_d3d12_backend.c`. Os dois experimentos ficam desligados por padrão. O callback de viewport experimental tenta gravar na command list durante a recepção dos métodos, fora do percurso normal de gravação dos draws. O cache experimental seleciona PSOs para triângulos legados com uma chave que omite as operações de stencil. Ele precisa de validação própria para ser usado em sombra ou iluminação.

As alterações recebidas e o binário anterior à restauração estão arquivados. A versão otimizada usa os samplers traduzidos do RSX, carrega as mipmaps do disco e aplica filtragem anisotrópica 8× às texturas mipmapped com filtro trilinear.

## AOT do decodificador Bink

O lançador `Ben 10 UA/Ben 10 UA.exe` abre o binário instalado em `Ben 10 UA/runtime` com `BEN10_BINK_AOT=1`. O caminho recompilado só é registrado para a imagem SPURS `0xEC7B4506F3710AF8`. O mesmo executável com `BEN10_BINK_AOT=0` usa o interpretador. O preparo da tarefa e os canais DMA permanecem no runtime SPURS.

```powershell
& .\Ferramentas\ben10-workspace.ps1 -Action Build `
    -BinkElf 'Ben10_Workspace/evidencias/bink-local.elf' `
    -RuntimeOutputDirectory 'Ben10_Workspace/build-optimized'
```

O arquivo do argumento `BinkElf` é o ELF SPU decodificado da cópia local do jogo. O gerador verifica o fingerprint e deixa o C gerado na área de build.

O comparativo em `evidencias/bink-native/run-v2-interpreter-clean` e `run-v2-aot` usou o mesmo executável e janelas de 64 s em segundo plano. O intervalo entre o primeiro e o último `Present` com desenho da primeira vinheta caiu de 29,377 s para 8,553 s. O P95 entre esses `Present` caiu de 351,4 ms para 99,5 ms e na segunda vinheta de 256,6 ms para 75,5 ms. A CPU acumulada foi de 214,406 s para 153,516 s, com os quatro filmes chegando ao título no modo AOT. As chamadas foram medidas com DXGI ocluído. O replay de imagem separado chegou ao menu e à primeira fase. O áudio audível precisa de teste interativo.

## Iluminação e texturas de Roma

A captura do disco BLUS30663 pelo RPCS3 mostra o mapa de sombras Z24S8 de 1024×1024 e o Z24S8 da cena lido como A8R8G8B8. O D3D12 conserva cada superfície de profundidade e stencil e empacota as amostras no formato esperado pelo shader. As operações de stencil distinguem frente e verso quando as máscaras e a referência são compatíveis. A leitura de uma superfície com o dobro da largura usa amostras únicas no D3D12. O MSAA real e máscaras ou referências distintas por face ficam pendentes.

O quadro jogável ultrapassa o limite antigo de 96 texturas. O cache agora comporta 256 e os uploads ocupam slots ao longo do quadro. A correção também evita que o upload sobrescreva descritores reservados aos draws. Os medidores do Omnitrix, as chamas e a fumaça aparecem nas capturas novas.

O replay `evidencias/iluminacao-roma/texturas-8x` passou pelas vinhetas, pelo menu, pela cutscene e pelo tutorial antes de chegar a Roma. Cada um dos quatro quadros jogáveis registrados amostrou 95 texturas com mais de um nível e teve zero texturas amostradas sem vínculo. Compare `frames/frame_074.bmp` com a captura do RPCS3 em `evidencias/iluminacao-roma-referencia`.

O lançador otimizado habilita `RSX_VP_STENCIL=1`, `RSX_ZETA_TEXTURES=1`, `RSX_TEXTURE_SAMPLERS=1`, `RSX_TEXTURE_MIPS=1` e `RSX_TEXTURE_ANISOTROPY=8`. Use `--sem-stencil` para desativar as duas opções de iluminação ou `RSX_TEXTURE_ANISOTROPY=1` para respeitar o filtro original do RSX.

## Integração NVIDIA no D3D12

A sondagem isolada do Streamline 2.14.16 retornou `eOk` para DLSS Super Resolution, Frame Generation e Reflex na RTX 5060 Ti. Para DLSS Quality a 1920×1080, o SDK indicou entrada a 1280×720, a resolução atual da cena. A consulta do dispositivo retornou DXR Tier 1.2 e agendamento de GPU acelerado ativo. Os registros estão em `evidencias/iluminacao-roma/streamline-probe/feature-probe.log` e `gpu-probe.log`. [Streamline 2.14.16](https://github.com/NVIDIA-RTX/Streamline/releases/tag/v2.14.16) [Consulta DXR no D3D12](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ns-d3d12-d3d12_feature_data_d3d12_options5)

| Recurso | Integração no port |
| --- | --- |
| DLSS Super Resolution | Na gravação de comandos do D3D12, preparar cor e profundidade da cena antes da interface. Produzir vetores de movimento a partir da câmera e das posições anterior e atual da geometria, inclusive de personagens animados. Avaliar em 1280×720 com saída 1920×1080 e compor o HUD na resolução de saída. Reiniciar o histórico após trocas de câmera e na transição de vídeo para jogo. [Guia DLSS](https://github.com/NVIDIA-RTX/Streamline/blob/v2.14.16/docs/ProgrammingGuideDLSS.md) |
| DLSS Frame Generation | Integrar o Streamline na criação da swap chain e associar profundidade, vetores de movimento e marcadores Reflex ao mesmo quadro apresentado. Fornecer cor sem HUD e alfa da interface para conservar os medidores. Ativar depois de medir a cadência dos quadros gerados pelo jogo. [Guia DLSS-G](https://github.com/NVIDIA-RTX/Streamline/blob/v2.14.16/docs/ProgrammingGuideDLSS_G.md) |
| Sombras com ray tracing | Recuperar a geometria em espaço de mundo e as transformações usadas pelos draws RSX, construir BLAS e TLAS e testar uma luz de Roma. O controle deve permitir compará-la à sombra que o jogo já rasteriza. [Especificação DXR](https://microsoft.github.io/DirectX-Specs/d3d/Raytracing.html) |

## Tela de título

A captura de 47 operações em `evidencias/fidelidade/titulo-front-face` mostra o logotipo, o fundo da galáxia e `PRESS START` no backbuffer a 1280×720. O backend inicializa a limpeza Z24S8 com profundidade 1 e stencil 0 e a face frontal com orientação anti-horária. A captura com só a limpeza corrigida mostra os planetas em `0x0E4F0000`, mas a passagem de tela cheia ainda os descarta com a orientação anterior. O teste do FIFO cobre esses valores iniciais e a decodificação dos formatos Z16 e Z24S8. [Estado inicial no RPCS3](https://github.com/RPCS3/rpcs3/blob/master/rpcs3/Emu/RSX/rsx_methods.cpp)

`RSX_CAP_CHECKPOINTS=14:15` grava a superfície de destino logo após as operações 14 a 28. Use `RSX_CAP_MAXDRAWS` junto de `RSX_CAP_MINDRAWS` para selecionar um lote da tela em análise. O manifesto inclui o formato, a máscara e o valor de profundidade de cada limpeza.

## Áudio na entrada em Roma

O FMOD chama `cellAudioCreateNotifyEventQueue` e depois `cellAudioSetNotifyEventQueue` com a mesma chave. O runtime reutiliza essa inscrição e entrega um evento por bloco de 256 amostras. O teste `test_audio_ring.c` exercita as duas chamadas juntas e confirma que a remoção encerra a entrega.

A cutscene `romd_a.bik` tem 1.859 quadros a 30 fps. No replay sem comandos durante o vídeo, o port apresentou cerca de 13 quadros por segundo em segundo plano. O PCM antes do WASAPI contém lacunas, mesmo com a cadência do mixer próxima de 187,5 blocos por segundo e zero amostras descartadas por falta de espaço no dispositivo. Há lacunas também depois da abertura do banco de vozes de Roma. Cadência fixa do mixer e recompilação do SPU do FMOD foram avaliadas em executáveis isolados.

Na pré-missão de The Catacombs, o rastreio encontrou cerca de 14 blocos produzidos por segundo, diante dos 187,5 que o mixer consome. Na amostra detalhada, a troca de eventos entre as threads ficava em torno de 0,1 ms e o trabalho entre os eventos executava mais de um milhão de instruções da SPU por bloco. Recompilar o mixer e dois módulos de áudio ainda deixou as lacunas no replay que entrou em Change Forms. Os registros estão em `Ben10_Workspace/evidencias/pre-missao-cadencia`.

O build experimental com `-FmodBlocks` gera blocos nativos de mixagem a partir do `EBOOT.elf` local de BLUS30663. Ele também acelera a decodificação ADPCM mono e estéreo dos bancos de áudio da fase. O runtime verifica o código, as tabelas e os pontos de chamada na memória local da SPU antes de usar o decodificador nativo. O interpretador atende às chamadas fora das condições verificadas.

O teste `Ben10_Port/spu/tests/test_fmod_adpcm.c` compara o PCM e os registradores que o chamador usa em 1.536 casos sintéticos. O registro `[audio-source]` mostra quantos blocos o jogo produziu por segundo, o ritmo aplicado pelo ajuste de áudio e quantos blocos ficaram sem som por falta de dados. `BEN10_FMOD_TIMING=1` também mostra quando o decodificador nativo entrou em uso e quanto tempo a thread do FMOD passou esperando eventos.

## Apresentação e seleção de aliens

O perfil otimizado define `D3D12_VSYNC=0`. O DXGI usa intervalo zero no `Present` e habilita tearing quando o driver anuncia suporte. O loop externo do RSX passa a consultar a fila a cada 1 ms nesse perfil. As quatro vinhetas de abertura `cartnet`, `d3`, `papaya` e `havok` têm taxa codificada de 29,97 fps. A entrega das vinhetas em segundo plano ainda varia durante a decodificação. [VSync desligado no DXGI](https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/variable-refresh-rate-displays)

O caminho D3D12 copia os 16 registradores constantes de vértice em bloco e decodifica as matrizes de atributos ativas. Nos lotes indexados, resolve a base e a largura dos índices uma vez por comando do FIFO. O teste de vértices comparou 14.400 configurações bit a bit. O replay percorreu a pré-missão, o menu Change Forms e a entrada em The Catacombs com o HUD. A contagem de lotes com desenho no `present.csv` mede o trabalho do port durante o teste em segundo plano.

A sequência capturada no original mostra a cena introdutória e a fala da Gwen antes de o Omnitrix aparecer na câmera jogável. Use os marcos visuais e o registro de confirmações para interpretar a espera pelo HUD. As evidências do port estão em `evidencias/iluminacao-roma/audio-base-sem-input` e `audio-fila-unica`.

## Primeira fase

Com os valores iniciais de profundidade e orientação corrigidos, a captura estendida em `evidencias/fidelidade/fase-transicao-capturas` mostra o corredor no quadro final aos 127 s e Ben com HUD a partir de 138 s. A contagem começa no primeiro lote D3D12 e o teste pula as vinhetas iniciais. As passagens que leem a própria superfície usam `GCM_RT_FEEDBACK=1`, agora definido pelo lançador.

O reteste em `evidencias/fidelidade/fase-controle-reteste` enviou os botões via `PAD_FILE` depois que o personagem e o HUD apareceram. Os quadros 078, 080 e 082 mostram a postura antes do ataque, o chute e a recuperação. Com o analógico para frente entre 150 e 159 s, os quadros 118 a 154 mostram Ben atravessando o corredor e chegando ao salão com tochas. Confira `actions.json`, `ataque.png` e `movimento.png`. Esse recorte termina no salão. A equivalência de materiais, iluminação, áudio e da sequência completa da fase precisa de comparação com o original.

Nos primeiros quadros da fase, o pós-processamento conserva a imagem até o draw 749 de um lote de 940 operações. O draw 750 é um quad preto com alfa 1 e produz o escurecimento de tela cheia. Na captura mais longa esse escurecimento termina e aparecem o cenário, o personagem e o HUD. O número do draw varia conforme o lote.

Use o mesmo ponto do disco original no RPCS3 e no port. Nas capturas anteriores às correções de profundidade e orientação, a cena aparecia em `0x0E4F0000` e o backbuffer permanecia preto. Mantenha o orçamento de 524.288 posições no buffer de vértices ao comparar as capturas, para incluir os draws finais.

O teste em `Ben10_Workspace/evidencias/primeira-fase/fp-constantes-por-draw` abriu os dados da fase, scripts de ataque e bancos de som. O frame capturado tinha 941 operações. `0x0E4F0000` tinha 921.600 pixels RGB diferentes de preto e o backbuffer tinha zero. O cache D3D12 agora compila shaders que leem as constantes RSX em `b1` e usa o hash estrutural. `FP_CONSTBUF=0` seleciona a compilação literal e inclui os valores na chave do cache. O resultado da captura indica que a correção do cache foi insuficiente para mostrar a cena.

`RSX_CAP=1`, `RSX_CAP_MINDRAWS=920` e `RSX_CAP_DRAW=744` incluem os atributos e o shader do draw investigado no manifesto. Confirme o índice pela linha que lê `0x0E4F0000` antes de aplicar o mesmo filtro a outro replay. O teste de composição em segundo plano silencia a saída de áudio do Windows.

O teste sem culling manteve o backbuffer preto. O VS da passagem envia `a8.xy` para `TEXCOORD5`, usado pelo PS para amostrar `t0` e `t1`. Os dois slots apontam para o render target intermediário. A captura com `DRAW_LIMIT=745` registrou primeiro um lote de transição de 758 operações e o draw 744 desse lote era outro. Use uma captura disparada pela passagem e pelo destino para validar a saída imediatamente antes e depois do pós-processamento.

1. Capture a escrita e a primeira leitura de cada superfície. Guarde offset, contexto DMA, formato, pitch, tamanho de rasterização, tamanho da textura, MSAA e ordem dos draws. A cena intermediária registrada tem 1280×720. O mesmo endereço aparece como textura linear registrada em 2560×720. Essa diferença precisa de validação no registrador de antialiasing antes de qualquer correção de resolve. [Gerenciamento de superfícies do RPCS3](https://github.com/RPCS3/rpcs3/blob/master/rpcs3/Emu/RSX/Common/surface_store.h)
2. Compare a saída após a composição com a saída após o pós-processamento. O PIX oferece inspeção da saída do VS, recursos vinculados, shader debugging e histórico por pixel. Use o readback local quando a captura PIX estiver indisponível. Confirme as transições RTV/SRV e as dimensões do recurso antes de alterar shaders. [Capturas de GPU no PIX](https://learn.microsoft.com/en-us/windows/win32/direct3dtools/pix/articles/gpu-captures/pix-gpu-captures) [Estados D3D12](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/ne-d3d12-d3d12_resource_states)
3. Grave um replay curto que entre na fase, mova a câmera, ande, pule, ataque um inimigo e verifique a reação. Confira geometria, skinning, colisão, efeitos e áudio contra a referência. Um hash do backbuffer identifica trocas de quadros. A validação do ataque depende também da animação e do efeito no alvo.

## Migração

| Ordem | Componente | Critério de aceite |
| --- | --- | --- |
| 1 | `ps3-harness` | Comparar capturas RSX locais, normalizar RGB e registrar a primeira divergência |
| 2 | `ps3-devices` | Implementar um percurso determinístico de textura até superfície com a captura de referência. Trocar a implementação pelo ponto de chamada existente |
| 3 | `ps3-runner` | Empacotar Windows x64 e integrar controle, áudio, foco da janela, vídeo, saves e configuração |
| 4 | `ps3-core` | Migrar fronteiras VM, LV2, SPU e MFC conforme os testes cubram o comportamento |

Mantenha a recompilação estática da PPU e a execução das SPUs como referência de comportamento. Ligue cada substituição em Rust por uma interface C pequena, com `#[repr(C)]`, tipos de largura fixa, tamanho de buffers explícito e responsabilidade de liberação documentada. Use `from_be_bytes` na fronteira dos dados guest e clock virtual nos testes de sincronização. [Guia de port do ps3recomp](https://github.com/sp00nznet/ps3recomp/blob/master/docs/GETTING_STARTED.md) [FFI no Rustonomicon](https://doc.rust-lang.org/nomicon/ffi.html)

Para o primeiro trecho do render em Rust, use D3D12 via `windows` para preservar os estados que já podemos inspecionar no Windows. Avalie `wgpu` com o replay quando as regras de formato, profundidade, blending e feedback estiverem cobertas. `ash` é o caminho de acesso direto a Vulkan se a validação do replay exigir sincronização e formatos mais específicos. [Rust for Windows](https://github.com/microsoft/windows-rs) [Exemplos wgpu](https://wgpu.rs/examples/) [ash](https://github.com/ash-rs/ash) [Sincronização no Vulkan](https://github.khronos.org/Vulkan-Site/guide/latest/synchronization_examples.html)

Depois de passar o replay de combate, meça `Present`, PPU, SPU, filas de áudio e trabalho D3D12 no mesmo trecho. Avalie os índices nativos e as superfícies de profundidade por endereço zeta, já trabalhados no upstream, como mudanças isoladas. Teste primeiro no Windows x86-64 em NVIDIA, AMD e Intel. Trate Vulkan no Linux e ARM64 como marcos com testes próprios. [Mudanças de vídeo do ps3recomp](https://github.com/sp00nznet/ps3recomp/blob/master/CHANGELOG.md) [Alvos Windows do Rust](https://doc.rust-lang.org/stable/rustc/platform-support/windows-msvc.html)

## Cadência da primeira fase

O lançador habilita `D3D12_NATIVE_INDICES=1` e reserva 524.288 vértices por lote de render. O caminho reaproveita vértices no mesmo lote de índices e mantém a ordem de triângulos entre comandos consecutivos do FIFO. As demais primitivas usam o caminho existente. Execute `AnalyzePacing` nos dois `present.csv` de `Ben10_Workspace/evidencias/cadencia-indices-v1`, com `-MinimumDraws 920`, para repetir a análise. [DrawIndexedInstanced](https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12graphicscommandlist-drawindexedinstanced)

| Métrica em segundo plano | Expansão na CPU | Índices nativos |
| --- | ---: | ---: |
| Mediana entre flips consecutivos | 93,1 ms | 54,5 ms |
| P95 entre flips consecutivos | 96,8 ms | 60,0 ms |
| Mediana de vértices e índices por quadro | 103,7 MiB | 40,8 MiB |
| Draws descartados por capacidade nos lotes analisados | 0 | 0 |

Os testes usaram a mesma sequência de input, pularam as vinhetas iniciais e mantiveram a cutscene da fase. O DXGI reportou a janela encoberta em ambas as execuções. O ganho mede a cadência do runtime nesse cenário. O backbuffer permaneceu preto nas capturas, e a comparação visual no monitor fica pendente.

A repetição com o profiler em `Ben10_Workspace/evidencias/cadencia-indices-v1/perfil` registrou 15.510 eventos sem descarte e mediana de 57,0 ms na fase com índices nativos. Em um intervalo de 470,6 ms entre pedidos de flip durante a cutscene, a PPU principal passou 466,5 ms nas esperas registradas de `usleep`, concentradas no retorno `0x006C9EF4`. Meça a conclusão da tarefa Bink e a publicação do progresso que essa rotina lê antes de alterar o tempo de espera.

## Progresso do Bink

Em `0x006C9EF0`, o chamador entra em `0x006E1038`. A rotina conserva a base em `r25` e a faixa da fila em `r26`. Ela compara a palavra em `base + 0x100 + faixa * 0x100` com o cursor em `base + 0x680 + faixa * 4`. Os pontos `0x006E10F0` e `0x006E11B0` fazem `sys_timer_usleep(400)` antes de repetir a comparação. Em `0x006E1258`, a PPU grava o cursor incrementado em dois.

Compile com `-RuntimeOutputDirectory` para gerar um candidato separado da cópia ativa. Com `BEN10_BINK_TRACE=1`, filtre `[bink-progress]` em `stderr.log`. Compare `seq`, `tick_us`, endereço, valor, `task_id` e `host_tid`. As escritas registradas são DMA PUT e stores atômicos bem-sucedidos que cobrem uma palavra dos dois endereços observados na última espera. A ausência de uma escrita nesse recorte também pode ocorrer quando ela precede a primeira espera ou atinge outra faixa da fila. O teste sintético valida o filtro por endereço e a leitura big-endian.

`AnalyzeBink -Trace <stderr.log>` ordena os eventos pela sequência e mede o intervalo entre a primeira espera observada e a próxima escrita DMA que altera a palavra de conclusão. Um intervalo pendente requer a leitura da sequência completa, incluindo os casos em que a espera termina fora do recorte registrado.

Em `evidencias/bink-progresso/execucao-fase`, a análise encontrou 217 esperas seguidas de escrita correspondente. A maior levou 595.476 µs, com a SPU em `0x03718` escrevendo o contador em `0x00A15600`. Esse resultado documenta o produtor do progresso para a retomada do diagnóstico de cadência.
