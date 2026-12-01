# Transformação Suprema

O mapeamento abaixo usa o `EBOOT.elf` de BLUS30663 com SHA-256 `a145f349f3203110551ead763d5b0a259c8ff45a074bf6bcc0ec6a98d2b925b2` e os scripts locais da mesma edição. Os arquivos `.ds.sdat.dec` começam com dois inteiros big-endian, `0x1BADBABE` e a quantidade de funções. Cada registro tem o CRC-32 do nome em minúsculas, o número de argumentos, a quantidade de palavras e as instruções do script.

## Formas

O script `global/scripts/gld_ps3.ds.sdat.dec`, no registro a partir de `0x5444`, define os valores numéricos das formas. As rotinas originais ficam em `global/scripts/globals.ds.sdat.dec`.

| Alien | Normal | Supremo | Rotina original | Modelo em `global/` |
| --- | ---: | ---: | --- | --- |
| Spidermonkey | 1 | 15 | `switch_ultspidermonkey` (`0x29A1FB23`) | `g_usm.ps3` |
| Humongousaur | 2 | 13 | `switch_ulthumongousaur` (`0xD322606E`) | `g_uhm.ps3` |
| Echo Echo | 3 | 14 | `switch_ultecho` (`0xD12B0644`) | `g_uec.ps3` |
| Swampfire | 4 | 12 | `switch_ultswampfire` (`0x9D32DDF9`) | `g_usf.ps3` |
| Big Chill | 5 | 16 | `switch_ultbigchill` (`0x18D05CF7`) | `g_ubc.ps3` |

A variável global `gCurrentCharacter` tem CRC `0x56E11ED3` e recebe esses valores. Ben tem valor 17. A rotina `switch_to_ultimate` (`0x1B73DA3C`) usa `gFormData[gFormData[preultimateform].ultimateform].switchformfunc`. A rotina `undo_ultimate_form` (`0x23679BF4`) usa `preultimateform` na volta.

## Swampfire em Paris

O registro `0x7F974D9E` apresenta as escolhas com botões de face. Triângulo escolhe Fogo Fátuo, Quadrado escolhe Water Hazard e Círculo escolhe NRG. A transformação usa os pulsos globais do Omnitrix em 0,3, 0,6 e 0,9 segundo. A escolha e a animação acontecem em objetos próprios de Paris.

O registro `0x16FB1E82` em `l_pari/scripts/l_pari.ds.sdat.dec` chama `switch_ultswampfire` no offset `0x22CC0`. O registro `0x9C1A4C97` a partir de `0x18390` pede o carregamento de `ult_swampfire` por meio da rotina global `0xC61AE271(form, nil, nil, nil, callback)`. Essa rotina inicia a troca descarregando as formas dos atalhos. O callback de Paris também prepara civis e objetos do encontro. O QTE opcional precisa carregar a forma Suprema individualmente para preservar as formas dos atalhos.

O log do percurso anterior até o HUD registrou `g_sf.ps3` e `scripts/atk_sf.ddf` para a forma normal. A forma Suprema usa `g_usf.ps3` e `scripts/atk_uf.ddf`. A presença dos arquivos no disco não garante que o jogo já os tenha carregado.

## Interface com a VM do jogo

- A busca global recebe o CRC em `r3`. O código fica em `0x00315900`, com OPD `0x008AE7E8` e TOC `0x008D5480`. Retorna o endereço de um valor de 8 bytes, com tipo de 16 bits em `+0` e dados de 32 bits em `+4`. O tipo 2 contém um float. O tipo 5 contém um ponteiro para uma função da VM.
- A entrada em `0x002FF3E4`, com OPD `0x008AD760` e o mesmo TOC, aceita `(função, 0, -1)` para uma chamada sem argumentos, conforme o chamador original em `0x0005EC48`.
- O loop principal chama `cellSysutilCheckCallback` com LR `0x000110F0` antes de atualizar o estado do jogo. A integração com a VM deve usar a thread principal fora de uma chamada de script.

- A rotina de câmera `0x0007DFD0` recebe o modo em `r3` e a opção de pular a transição de campo de visão em `r4`. O gerenciador só aplica a mudança em sua atualização, dentro de `0x0007C718`. A câmera fixa precisa do jogador e do personagem ativos.
- O script do Fogo Fátuo Supremo aplica `SetDamageMultiplier(1.0)` e `SetDamageFactor(0.5)` ao ator retornado pelo jogador. `GetEnergy` e `SetEnergy` usam valores até `1.0`. O custo e o ajuste de dano da versão opcional devem ser aplicados ao ator criado pelo QTE e removidos ao voltar à forma normal.

## Teste no executável

Durante a fase, transforme Ben em um dos cinco aliens da tabela e pressione Select no controle ou Tab no teclado. Depois que o modelo e os ataques forem carregados, a câmera aproxima o personagem. Pressione os quatro botões que aparecem, um por vez. No teclado, Z é X, X é Círculo, A é Quadrado e S é Triângulo. Start cancela a sequência e devolve o controle à fase.

O QTE carrega os ícones de controle de `global/gtex_s.ps3` da instalação local. O código chama diretamente as rotinas de transformação da tabela e usa os modelos e arquivos de ataques originais.

O QTE espera 0,9 segundo pelo enquadramento antes de exibir o primeiro aviso. Cada botão tem 1,4 segundo. A sequência muda a cada tentativa e evita botões consecutivos iguais. A transformação bem-sucedida custa 35 pontos percentuais de estamina. O multiplicador de dano de ataque da forma opcional é 0,85. `tests/test_ultimate_qte.cpp` exercita a elegibilidade, o sorteio, a leitura de botões, o tempo e o cancelamento.

Para preparar a atualização, rode `prepare_ultimate_scripts.py` com o `globals.ds.sdat.dec` local e um caminho de saída `ultimate-globals.ds`, então passe o resultado para `instalar-ben10-ua.ps1 -UltimateScriptsPath` junto do executável. O arquivo contém o novo código da mecânica e mantém intactas as rotinas originais. O pacote abre a cópia quando ela acompanha o runtime.
