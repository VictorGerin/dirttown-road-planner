# Arquitetura

No build do jogo que a DLL conhece, ela mesma lê o chão e a câmera (`game_view.cpp`, veja [API do jogo](api-jogo.md)):
não é preciso carrinho para planejar nem para ver as estacas. Em outro build vale o caminho de reserva do diagrama, em
que um script Luau lê o chão com `terrain.height` e marca as estacas. A terraplenagem automática (`Ctrl+U`) é sempre
do script.

```mermaid
sequenceDiagram
    participant J as Jogador
    participant D as DLL (C/C++)
    participant W as Thread de calculo
    participant L as Script Luau (maquina)
    participant T as Terreno do jogo

    J->>D: Ctrl+J (inicio, depois fim) e Ctrl+L ou "Planejar"
    D->>D: rp_create: grade grossa com jitter, fila de pedidos
    loop cada tick (60/s)
        L->>D: roadplanner.requests(300)
        D-->>L: {id, x, z, ...}
        L->>T: terrain.height(x, z), terrain.material(...)
        L->>D: roadplanner.supply(id, h, solo)
    end
    D->>W: todas as alturas chegaram (RP_READY)
    W->>W: A* no nivel; corredor; proximo nivel (ou estacas e greide)
    W-->>D: caminho, estacas, totais
    D-->>J: painel ImGui (planta, perfil, sliders)
    L->>D: roadplanner.stake(i)
    L-->>J: loader.marker (estacas 3D), loader.gauge (corte/aterro aqui)
    J->>L: Ctrl+U (host): terrain.flatten estaca por estaca
```

## Partes

| Parte | Arquivo | Thread | Faz |
|---|---|---|---|
| Núcleo | `core/src/rp.c` | qualquer | amostragem, A\*, corredor, greide (DP), estacas, sugestões; `rp_route` junta os trechos entre pontos obrigatórios. Não conhece o jogo |
| Câmera e chão | `mod/src/game_view.cpp`, `view_math.h` | principal / desenho | lê altura, solo e câmera do jogo; projeta pontos do mundo na tela |
| Estacas no mundo | `mod/src/stakes.cpp` | principal / desenho | hastes, linha da estrada, bandeiras e seta; corte e aterro relidos 10 vezes por segundo; conta como prontas as estacas a até 10 cm do greide |
| Ponte Luau | `mod/src/luau_api.cpp` | a dos scripts | `roadplanner.requests/supply/status/stake_count/stake/points/width` |
| Mini mapa e perfil | `mod/src/minimap.cpp` | desenho | relevo (grade 256 × 256), prévia, cliques, zoom |
| Alturas | `mod/src/ground_feed.cpp` | principal | responde aos pedidos do mapa e da rota, cerca de 2 ms por tick |
| Projeto | `mod/src/projects.cpp` | cálculo | arquivo texto em `projects\` (fora das threads do jogo) |
| Marcas e cálculo | `mod/src/planning.cpp` | própria (`Worker`) | início, fim, sugestões e desfazer; roda `rp_step` (A\*, DP) fora das threads do jogo |
| Painel | `mod/src/panel.cpp`, `ui.h` | desenho | as três etapas; `ui.h` calcula as larguras pelo espaço que existe, para nada sair da folha |
| Teclas | `mod/src/keys.cpp` | principal | início, fim, painel, calcular |
| Varas do jogo | `mod/src/planting.cpp`, `sticks.cpp` | principal | finca e tira as varas de marcação pela função do próprio jogo, poucas por quadro; só mexe nas do mod |
| Script | `mod/road_planner/scripts/road_planner.luau` | `step` e `render` | amostra o terreno, desenha estacas, terraplena. `tools/make_scripts.ps1` gera dele os dois scripts do carrinho |
| Estado comum | `mod/src/state.h` | todas | o que as partes compartilham e quem faz o quê |

## Concorrência

- Um único `std::mutex` protege o planejador.
- A thread de cálculo só segura o lock enquanto calcula, e só calcula quando **todas** as alturas pedidas chegaram.
  Nesse intervalo não há pedido aberto, então o Luau não perde nada.
- As funções Luau usam `try_lock`: se a thread está calculando, devolvem vazio e o jogo não espera. Uma altura não
  entregue continua aberta e é pedida de novo (rodízio).

## Multiplayer

- `terrain.height` e `loader.marker` funcionam em qualquer jogo.
- `terrain.flatten` só tem efeito no **host**. O script confere `loader.is_host()` antes.
- O plano é local a cada jogador. Para todos verem as mesmas estacas, todos precisam calcular com a mesma semente e
  os mesmos pesos. Uma ideia para depois é compartilhar o plano.
