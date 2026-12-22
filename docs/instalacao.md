# Instalação no jogo

> Versão 0.1.2 Alpha. Veja no [README](../README.md#versões) qual Mod Loader usar com o seu build do jogo. O mod é só a DLL:
> não precisa de script Luau, de Luau estendido nem de carrinho.

1. **Mod Loader:** instale o [Dirt Town Mod Loader](https://www.nexusmods.com/dirttown/mods/87) da tabela de versões.
2. **Compilar (ou baixe o zip da release):** rode `tools\fetch_sdk.bat` e depois `build.bat mod`.
3. **Copiar:** copie `mod\road_planner\mod.toml` e `road_planner.dll` para `Dirt Town\mods\road_planner\`, com o jogo fechado
   (a DLL fica travada enquanto ele roda). Se houver uma pasta `scripts\` de versões antigas, pode apagar.
4. **Conferir:** abra `mods\modloader.log` e procure:
   - `road_planner: pronto`;
   - `terreno: lido direto do jogo`;
   - `estacas: desenhadas na tela, pela camera do jogo`;
   - `maquinas: lidas direto do jogo`.

Se aparecer "o planejador fica sem terreno", o build do jogo não está na tabela de versões.

## Uso

1. Ande até o começo da estrada e aperte `Ctrl+J`; vá até o fim e aperte `Ctrl+J` de novo. Ou clique no mini mapa.
2. Aperte `Ctrl+L` para planejar. Ou abra o painel (`F7`) e siga as etapas 1, 2 e 3, segurando `Alt` para usar o mouse.
3. O mod lê o terreno sozinho, a pé mesmo. A barra de progresso anda conforme as alturas chegam.
4. Pronto: a etapa 3 mostra a próxima estaca e quantas já estão prontas, e as estacas aparecem no mundo com o corte ou aterro de cada uma.
   Siga a seta amarela no alto da tela. `Ctrl+H` esconde e mostra as estacas.
5. **Tentar outro caminho** (etapa 2) recalcula com outra semente.
6. **Fincar as varas** (etapa 3) põe uma vara de marcação do jogo em cada estaca. **Faça backup do save antes:** as varas ficam gravadas.
