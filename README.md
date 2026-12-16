# Dirt Town Road Planner

Mod para **Dirt Town** que planeja estradas pelo terreno e marca as estacas no jogo.

- **Busca ponderada (A\*)** entre dois pontos, com pesos ajustáveis: distância, terraplenagem, rampa, curvas e tipo de solo.
- **Amostragem multi-resolução com jitter:** uma grade grossa primeiro, depois grades cada vez mais finas só num corredor em volta do traçado. A fase da grade e a posição de cada amostra são aleatórias, controladas por uma **semente**: a mesma semente repete o resultado, outra semente gera uma alternativa.
- **Greide ótimo:** programação dinâmica que minimiza corte + aterro respeitando a rampa máxima.
- **No jogo:** painel com sliders, planta e perfil (Dear ImGui); estacas 3D com corte/aterro (`loader.marker`); terraplenagem automática opcional (`terrain.flatten`).

> **Estado:** o núcleo, o simulador e os testes rodam e passam fora do jogo. A DLL compila com o SDK do Mod Loader 4.x,
> mas **ainda não foi testada dentro do jogo**. Veja [docs/roadmap.md](docs/roadmap.md).

![Traçado equilibrado no terreno sintético](docs/img/plano_equilibrado.png)

*Terreno sintético de 1 km²: crista de rocha (cinza), vale com lama (marrom). Pontos amarelos = grade de 32 m;
azul/rosa/verde = níveis 16, 8 e 4 m, só no corredor. Linha vermelha = traçado; pontos brancos = estacas.*

## Estrutura

| Pasta | O que tem |
|---|---|
| `core/` | O planejador em C puro, sem dependências ([rp.h](core/include/rp.h)) |
| `sim/` | Simulador fora do jogo: terreno sintético, gera imagens BMP e CSV de estacas |
| `tests/` | Testes do núcleo (plano, determinismo por semente, muro com passagem, greide) |
| `mod/src/` | A DLL do mod (C++): ponte Luau, thread de cálculo, painel ImGui, teclas |
| `mod/road_planner/` | O pacote do mod: `mod.toml`, a DLL compilada e o script Luau |
| `docs/` | Arquitetura, amostragem, função de custo, API do jogo, instalação, roadmap |

## Compilar

Precisa do Visual Studio 2022+ com "Desenvolvimento para desktop com C++".

```bat
build.bat              :: núcleo + simulador + testes (roda os testes)
tools\fetch_sdk.bat    :: baixa o SDK do Mod Loader (veilednet/DirtTownModLoader) em third_party\
build.bat mod          :: também a DLL: mod\road_planner\road_planner.dll
```

## Testar sem o jogo

```bat
mkdir out
build\rp_sim.exe --alts 3 --balance 0.5 --out out
```

| Opção | Padrão | O que faz |
|---|---|---|
| `--balance` | — | 0 = estrada mais curta, 1 = menos terraplenagem |
| `--seed`, `--alts` | 1, 1 | semente inicial e quantas alternativas (sementes seguidas) |
| `--gmax`, `--gideal` | 0.12, 0.06 | rampa máxima e ideal (fração) |
| `--curve` | 1.5 | peso das curvas |
| `--coarse`, `--fine` | 32, 4 | célula da grade grossa e da final (m) |
| `--jitter` | 0.8 | quanto cada amostra se move dentro da célula (0..1) |
| `--budget` | 300 | alturas respondidas por tick (simula o custo no jogo) |
| `--ax --az --bx --bz` | 80 120 930 900 | início e fim |
| `--terrain` | 7 | semente do terreno sintético |

Exemplo (terreno sintético, A→B em linha reta = 1153 m):

| Pesos | Comprimento | Corte + aterro | Rampa máx | Amostras | Ticks |
|---|---|---|---|---|---|
| `--balance 0.05` (curta) | 1401 m | 393 m³ | 12,0 % | 10 302 | 38 |
| `--balance 0.5`, sementes 1, 2, 3 | 1438 / 1462 / 1444 m | 174 / 99 / 285 m³ | 12 / 9 / 12 % | 12 832 / 20 164 / 42 011 | 46 / 71 / 145 |
| `--balance 0.95` (menos terra) | 2311 m | 161 m³ | 8,5 % | 43 174 | 149 |

Com 300 alturas por tick, 150 ticks = 2,5 s de jogo.

## No jogo

Veja [docs/instalacao.md](docs/instalacao.md). Resumo: Mod Loader 4.x com `extended luau = true`, a pasta
`mod/road_planner` em `Dirt Town\mods\`, e o script Luau ligado a uma máquina (um "GPS de topografia").

| Tecla (padrão) | Ação |
|---|---|
| `F7` | abre/fecha o painel |
| `Ctrl+J` / `Ctrl+K` | marca início / fim onde você está |
| `Ctrl+L` | calcula |
| `Ctrl+U` | terraplenagem automática ao longo das estacas (host) |

## Documentação

- [Arquitetura](docs/arquitetura.md): quem faz o quê (DLL, Luau, jogo)
- [Amostragem](docs/amostragem.md): multi-resolução, jitter, corredor, re-alargamento
- [Função de custo](docs/custo.md): os pesos e como normalizar
- [API do jogo](docs/api-jogo.md): o que o Mod Loader oferece de terreno, mapa e marcação
- [Instalação](docs/instalacao.md) · [Roadmap](docs/roadmap.md)

Licença MIT. Usa o SDK do [Dirt Town Mod Loader](https://github.com/veilednet/DirtTownModLoader) (MIT) e Dear ImGui (MIT), baixados na compilação.
