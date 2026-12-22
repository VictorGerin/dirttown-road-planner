# Arquitetura

O mod é só a DLL. Nos builds do jogo que ela conhece, lê sozinha o chão, a câmera e a lista de máquinas
(`game_view.cpp`, `machines.cpp`, veja [API do jogo](api-jogo.md)). Não há script Luau nem carrinho.

```mermaid
sequenceDiagram
    participant J as Jogador
    participant D as DLL (thread principal)
    participant W as Thread de calculo
    participant T as Memoria do jogo

    J->>D: Ctrl+J (inicio, depois fim) e Ctrl+L ou "Planejar"
    D->>W: rp_create: grade grossa com jitter, fila de pedidos
    loop cada tick (60/s)
        D->>W: pedidos de altura abertos
        D->>T: le altura do chao em cada ponto
        D->>W: supply(id, h)
    end
    W->>W: A* no nivel; corredor; proximo nivel
    W->>W: Douglas-Peucker + spline cubica C2 com raio minimo; estacas e greide
    W-->>D: caminho, estacas, totais
    D-->>J: painel ImGui (mini mapa, perfil), estacas e seta na tela
    J->>D: "Fincar as varas": varas do proprio jogo nas estacas
```

## Partes

| Parte | Arquivo | Thread | Faz |
|---|---|---|---|
| Núcleo | `core/src/rp.c` | qualquer | amostragem, A\*, corredor, eixo em spline, greide (DP), estacas, sugestões; `rp_route` junta os trechos entre pontos obrigatórios. Não conhece o jogo |
| Câmera e chão | `mod/src/game_view.cpp`, `view_math.h` | principal / desenho | lê altura, solo e câmera do jogo; projeta pontos do mundo na tela |
| Máquinas | `mod/src/machines.cpp` | principal | lê a lista de máquinas do site a cada 30 ticks, para o mini mapa |
| Estacas no mundo | `mod/src/stakes.cpp` | principal / desenho | hastes, linha da estrada, bandeiras e seta; corte e aterro relidos 10 vezes por segundo; conta como prontas as estacas a até 10 cm do greide |
| Mini mapa e perfil | `mod/src/minimap.cpp` | desenho | relevo, máquinas, prévia, cliques, zoom; norte para cima como no mapa do jogo |
| Alturas | `mod/src/ground_feed.cpp` | principal | responde aos pedidos do mapa e da rota, cerca de 2 ms por tick |
| Projeto | `mod/src/projects.cpp` | cálculo | arquivo texto em `projects\` (fora das threads do jogo) |
| Marcas e cálculo | `mod/src/planning.cpp` | própria (`Worker`) | início, fim, sugestões e desfazer; roda `rp_step` (A\*, DP) fora das threads do jogo |
| Painel | `mod/src/panel.cpp`, `ui.h` | desenho | as três etapas; `ui.h` calcula as larguras pelo espaço que existe, para nada sair da folha |
| Teclas | `mod/src/keys.cpp` | principal | início, fim, painel, calcular |
| Varas do jogo | `mod/src/planting.cpp`, `sticks.cpp` | principal | finca e tira as varas de marcação pela função do próprio jogo, poucas por quadro; só mexe nas do mod |
| Estado comum | `mod/src/state.h` | todas | o que as partes compartilham e quem faz o quê |

## Eixo da estrada

O A\* anda numa grade com 16 direções, o que deixa degraus mesmo em chão plano. Depois dele:

1. **Douglas-Peucker** guarda só os pontos que se afastam mais de `spline_tol` (0,5 m) da reta entre os vizinhos.
2. Por esses pontos passa uma **spline cúbica natural** (contínua até a 2ª derivada, 2ª derivada zero nas pontas), parametrizada pelo comprimento.
3. Se algum trecho tem raio menor que `min_radius` (15 m, ajustável no painel; 0 desliga), os pontos daquele trecho
   são puxados para o meio dos vizinhos e a spline é refeita; em último caso o ponto é retirado.

Cada trecho entre pontos obrigatórios é uma spline separada: no ponto obrigatório pode haver um canto.
Zigue-zague de serra com rampa máxima baixa precisa de grampos fechados; nesse caso use raio 0.

## Concorrência

- Um único `std::mutex` protege o planejador.
- A thread de cálculo só segura o lock enquanto calcula, e só calcula quando **todas** as alturas pedidas chegaram.
- A leitura de alturas usa `try_lock`: se a thread está calculando, espera o próximo tick e o jogo não trava.

## Multiplayer

- O plano é local a cada jogador. Para todos verem as mesmas estacas, todos precisam calcular com a mesma semente e
  os mesmos pesos. Não testado.
