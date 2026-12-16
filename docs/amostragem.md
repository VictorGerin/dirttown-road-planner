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

## Reaproveitamento

As amostras ficam num hash espacial. Um nó novo que caia a menos de 1/4 da célula de uma amostra antiga reaproveita
a leitura. As estacas reaproveitam amostras a menos de 5 cm.

## Custo no jogo

Com 300 alturas por tick (60 ticks/s), um traçado de ~1,4 km no simulador precisa de 10 a 42 mil amostras, ou seja,
de 38 a 145 ticks (menos de 2,5 s). As sementes que disparam o re-alargamento ficam no topo dessa faixa.
