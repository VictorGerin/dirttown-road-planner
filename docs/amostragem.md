# Amostragem multi-resolução

Amostrar o mapa inteiro a 4 m custaria cerca de 65 mil leituras por km². O planejador começa grosso e só refina
onde a estrada pode passar.

```mermaid
flowchart LR
    A[Nivel 0: grade 32 m<br/>area A-B + margem] --> B[A* ponderado]
    B --> C{celula / 2 >= fina?}
    C -- sim --> D[Corredor em volta do caminho<br/>mais largo onde o relevo e acidentado]
    D --> E[Nova grade com fase aleatoria<br/>jitter em cada amostra]
    E --> F[A* so no corredor]
    F --> G{custo subiu muito?}
    G -- sim --> H[corredor x2, refaz o nivel] --> E
    G -- nao --> C
    C -- nao --> I[Suaviza o eixo<br/>estacas a cada 20 m<br/>greide por DP]
```

## Níveis

| Nível | Célula | Onde |
|---|---|---|
| 0 | `cell_coarse` (32 m) | retângulo A–B mais uma margem de `margin` × \|AB\| (35 %) |
| 1, 2, ... | metade da anterior | corredor de `corridor` (2,5) células **do nível anterior** em volta do caminho |
| último | `cell_fine` (4 m) | idem |

O critério de parada é chegar a `cell_fine`, ou, se `stop_rel > 0`, o custo mudar menos que essa fração entre dois
níveis.

## Aleatoriedade (jitter)

- **Fase da grade:** em cada nível a origem da grade é deslocada por um valor aleatório entre 0 e o tamanho da
  célula, nos dois eixos.
- **Jitter por amostra:** cada nó vai para um ponto aleatório dentro da sua célula (`jitter` = 0,8 → até ±40 % da
  célula). É amostragem estratificada: cobre o terreno por igual, mas nunca do mesmo jeito.
- **Desempate:** o A\* soma um ruído minúsculo a cada nó, para alternativas de custo igual variarem com a semente.
- **Semente (`seed`):** a mesma semente repete tudo. O painel tem **"Outra alternativa"**, que soma 1 à semente.

## Corredor adaptativo

- **Relevo:** para cada ponto do caminho, o planejador guarda o maior "excesso" para um vizinho, ou seja, o desnível
  além do que a rampa máxima permite. Onde ele chega a `relief_widen` (4 m), o corredor dobra de largura.
- **Re-alargamento:** se o custo de um nível sobe mais que `reexpand` (25 %) em relação ao anterior, e mais que o
  equivalente a uma estrada 25 % mais longa, o nível fino enxergou um obstáculo que o grosso não viu. O corredor
  dobra e o nível é refeito, até `max_reexpand` (4) vezes por nível.
  - O teste `muro` mostra o caso: um muro de 20 m de espessura passa entre as amostras de 32 m, e a única passagem
    está a 200 m da linha reta.

## O chão em volta de cada ponto

Uma altura só não diz se ali há uma estrada plana ou uma encosta. Por isso cada ponto lê mais `patch_points` (16)
alturas em volta, em lugares aleatórios:

- **Distribuição:** normal em X e em Z, com centro no ponto. O desvio-padrão é `patch_spread` (0,5) do limite; o que
  cai fora do limite é sorteado de novo.
- **Limite (`patch_reach`):** 0 = borda da estrada (meia largura); 1 = metade do caminho até o próximo ponto (meia célula). As estacas usam sempre a borda da estrada.
- **Conta:** um plano por mínimos quadrados dá a inclinação e o seu sentido. O que sobra é a rugosidade.
- **Lugares por célula (`spot_tries`, 4):** nas células com mais do dobro da largura da estrada, o nó testa vários
  lugares e fica no mais plano. Assim a busca grossa não passa por cima de uma estrada estreita sem vê-la.

`patch_points` = 0 desliga tudo isso.

## O relevo entre os pontos

Visto como um sinal, o terreno pode mudar mais rápido do que a distância entre as leituras. Sorteio troca o alias por
ruído, mas só ler mais junto mostra o que há ali. O jogo guarda o chão em células de 0,25 m: abaixo disso não há mais nada para ler.

- **Na busca:** cada caminho achado é lido ao longo dele, a cada `check_step` (1 m), com um sorteio dentro de cada intervalo. A
  menor terra que deixa o trecho dentro da rampa máxima entra no custo, e o A\* roda de novo. Para quando o melhor
  caminho já foi lido, ou depois de `check_rounds` (10) caminhos por nível; fica o melhor dos lidos.
- **Na estrada pronta:** o chão entre as estacas é lido a cada `ground_step` (a célula do jogo, 0,25 m). O greide usa a média
  ponderada em volta de cada estaca, e os volumes somam todas as leituras. O gráfico do perfil mostra essas leituras.

O que ainda pode escapar: a busca só lê os caminhos que ela mesma achou promissores, e a largura da pista é estimada pelos
pontos em volta, não lida inteira.

## Borda do mapa

O mod lê no jogo o retângulo do mapa. O eixo da estrada nunca passa a menos de meia largura + `edge_margin` (5 m) da
borda, então a pista inteira fica dentro. Como a área que sobra é um retângulo, as ligações entre pontos e as curvas
suavizadas também ficam. Uma marca do jogador dentro dessa faixa continua valendo: a estrada sai dela para dentro, sem chegar
mais perto da borda do que a própria marca, e o painel avisa. Com o carrinho de topografia (versão do jogo que a DLL não
conhece) o limite do mapa não é lido, e essa proteção não funciona.

## Reaproveitamento

As amostras ficam num hash espacial. Um nó novo que caia a menos de 1/4 da célula de uma amostra antiga reaproveita
a leitura. As estacas reaproveitam amostras a menos de 5 cm.

## Custo no jogo

Com 300 alturas por tick (60 ticks/s), um traçado de ~1,4 km no simulador precisa de 10 a 42 mil amostras só com a altura do ponto,
ou seja, de 38 a 145 ticks (menos de 2,5 s). As sementes que disparam o re-alargamento ficam no topo dessa faixa.

Com os 16 pontos em volta, a média medida no simulador foi de 380 mil leituras, ou cerca de 21 s nesse ritmo (com 8
pontos: 200 mil, 11 s). Quando a DLL lê o terreno direto, o limite é 2 ms por tick, não 300 alturas.
