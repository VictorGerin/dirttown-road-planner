# Instalação no jogo

> Nada disto foi testado dentro do jogo ainda. Os passos seguem a documentação do Mod Loader 4.x.

1. **Mod Loader:** instale o [Dirt Town Mod Loader](https://www.nexusmods.com/dirttown/mods/87) 4.x.
2. **Luau estendido:** em `Dirt Town\mod_configs\mod_loader.ini`, coloque `extended luau = true` e reinicie o jogo.
   Isso vale para todos os scripts instalados: use só com mods de confiança.
3. **Compilar:** rode `tools\fetch_sdk.bat` e depois `build.bat mod`.
4. **Copiar:** copie `mod\road_planner\` (com `mod.toml`, `road_planner.dll` e `scripts\`) para `Dirt Town\mods\road_planner\`.
5. **Ligar o script a uma máquina:** a tabela `roadplanner` só é usada por um script de máquina. O caminho mais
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
   - `road_planner: Luau function roadplanner.requests added`;
   - `luau: the loader's libraries are in the game's scripts`.

## Uso

1. Ande até o começo da estrada e aperte `Ctrl+J`; vá até o fim e aperte `Ctrl+K`.
2. `F7` abre o painel: ajuste os pesos e clique **Planejar**, ou use `Ctrl+L`.
3. A máquina com o script precisa estar no site, porque é ela que lê o terreno. A barra de progresso anda conforme
   as alturas chegam.
4. Pronto: o painel mostra a planta e o perfil, e as 24 estacas mais próximas aparecem no mundo com o corte ou
   aterro de cada uma.
5. **Outra alternativa** recalcula com outra semente.
6. `Ctrl+U` (só no host) terraplena o leito estaca por estaca com `terrain.flatten`. **Faça backup do save antes:**
   mudanças no terreno ficam gravadas.
