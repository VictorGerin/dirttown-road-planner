# Instalação no jogo

> Versão 0.1.1 Alpha. Veja no [README](../README.md#versões) qual Mod Loader usar com o seu build do jogo. As varas de marcação ainda estão em teste dentro do jogo.

1. **Mod Loader:** instale o [Dirt Town Mod Loader](https://www.nexusmods.com/dirttown/mods/87) da tabela de versões.
2. **Luau estendido:** em `Dirt Town\mod_configs\mod_loader.ini`, coloque `extended luau = true` e reinicie o jogo.
   Isso vale para todos os scripts instalados: use só com mods de confiança.
3. **Compilar:** rode `tools\fetch_sdk.bat` e depois `build.bat mod`.
4. **Copiar:** copie `mod\road_planner\` (com `mod.toml`, `road_planner.dll` e `scripts\`) para `Dirt Town\mods\road_planner\`.
5. **Carrinho (opcional):** só é preciso para a terraplenagem automática (`Ctrl+U`) ou se o `modloader.log` disser
   "versao do jogo desconhecida". A tabela `roadplanner` só é usada por um script de máquina. O caminho mais
   simples é um item leve no formato 2 do jogo (um "GPS de topografia") cujo manifesto aponte o script:

   ```toml
   [scripts]
   step = "road_planner.luau"
   render = "road_planner.luau"
   ```

   Os nomes exatos dos campos e de onde fica o arquivo seguem o guia do formato 2 da sua versão do jogo (página MODS).
   Confira com `python tools/dt_check.py` do loader. Outra opção é acrescentar as funções `step` e `render` deste
   script ao script de uma máquina que você já usa.
6. **Conferir:** abra `mods\modloader.log` e procure:
   - `road_planner: pronto`;
   - `terreno: lido direto do jogo, sem carrinho`;
   - `estacas: desenhadas na tela, pela camera do jogo`;
   - `road_planner: Luau function roadplanner.requests added`;
   - `luau: the loader's libraries are in the game's scripts`.

## Uso

1. Ande até o começo da estrada e aperte `Ctrl+J`; vá até o fim e aperte `Ctrl+J` de novo.
2. Aperte `Ctrl+L` para planejar. Ou abra o painel (`F7`) e siga as etapas 1, 2 e 3, segurando `Alt` para usar o mouse.
3. O mod lê o terreno sozinho, a pé mesmo. A barra de progresso anda conforme as alturas chegam.
4. Pronto: a etapa 3 mostra a próxima estaca e quantas já estão prontas, e as estacas aparecem no mundo com o corte ou aterro de cada uma.
   Siga a seta amarela no alto da tela. `Ctrl+H` esconde e mostra as estacas.
5. **Tentar outro caminho** (etapa 2) recalcula com outra semente.
6. `Ctrl+U` (só no host, com o carrinho no site) terraplena o leito estaca por estaca com `terrain.flatten`. **Faça backup do save antes:**
   mudanças no terreno ficam gravadas.
