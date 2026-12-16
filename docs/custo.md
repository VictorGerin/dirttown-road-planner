# Função de custo

Cada passo do A\* entre dois nós *u* → *v*, de comprimento *d* e desnível *Δh*, custa:

```
custo = w_dist  · d
      + w_terra · solo · ½ · excesso · max(d, excesso / rampa_max)     (excesso = |Δh| − rampa_max · d, se > 0)
      + w_rampa · d · ((min(s, rampa_max) − rampa_ideal) / (rampa_max − rampa_ideal))²   (s = |Δh| / d, se s > ideal)
      + w_curva · célula · (ângulo / 45°)²
      + w_solo  · d · (solo − 1)                                       (se solo > 1)
      + travessia (passos diagonais e em L)
```

e, com sugestões do jogador, medidas no meio do passo:

```
preferir:  custo × (1 − força · min(1, 2·(1 − dist/raio)))       (dentro do raio)
evitar:    passo proibido (força 0)  ou  + força · d · (1 − dist/raio)
```

A heurística passa a ser `w_dist · (1 − maior força de preferência) · distância em linha reta`. Assim ela continua
sem superestimar, e o A\* continua ótimo. Pontos obrigatórios dividem a rota em trechos (`rp_route`), e o greide de
cada trecho começa e termina no terreno do ponto.

| Termo | Incentiva | Observação |
|---|---|---|
| Distância | estrada curta | também é a heurística do A\* (`w_dist` × distância em linha reta), que nunca superestima, então o caminho é ótimo na grade |
| Terraplenagem | pouco corte/aterro | um desnível acima da rampa máxima precisa de uma rampa de `excesso / rampa_max` metres para ser absorvido. O volume é a cunha ½ · excesso · rampa · largura, dividido pela largura e por 1 m de profundidade, o que dá "metros de estrada equivalente" |
| Rampa | estrada confortável | zero até a rampa ideal; cresce ao quadrado até a máxima. Acima da máxima, o termo de terra assume |
| Curva | traçado suave | 16 direções de passo (incluindo movimentos em L), então os ângulos vão de 22,5° em 22,5° |
| Solo | evitar rocha e lama | o fator de solo vem do Luau (`terrain.material`); 1 = terra comum |
| Travessia | não "furar" quinas | um passo diagonal passa entre dois outros nós: se algum deles está muito acima ou abaixo da reta entre as pontas, cobra como terra (peso ½) |

## As barras do painel

| Barra | Parâmetro |
|---|---|
| **Curta ↔ Menos terra** | `rp_params_balance(b)`: `w_dist = 0,05 + 0,95·(1−b)`, `w_terra = 3·b`. `w_dist` nunca chega a 0, para o A\* continuar rápido |
| Rampa ideal %, Rampa máxima % | `grade_ideal`, `grade_max` (6 % e 12 %) |
| Peso da rampa | `w_grade` (4) |
| Suavidade das curvas | `w_curve` (1,5) |
| Evitar rocha / lama | `w_soil` (0,5) |
| Largura da estrada | `road_width` (6 m): entra nos volumes |
| Resolução final | `cell_fine` (4 m) |
| Distância entre estacas | `station_spacing` (20 m) |

## Greide (perfil vertical)

O A\* só estima a terra passo a passo. Depois que o eixo está pronto:

1. O eixo é suavizado (Chaikin, 2 passadas). Vértices em terreno acidentado não são cortados, para a curva não
   invadir a quina de um obstáculo.
2. Estacas são marcadas a cada `station_spacing` e a altura de cada uma é lida no jogo.
3. Uma **programação dinâmica** escolhe a cota do greide em cada estaca, com passos de `grade_step` (5 cm). Ela
   minimiza Σ |greide − terreno| com |greide[i+1] − greide[i]| ≤ rampa_max × espaçamento, e as pontas presas no
   terreno. Uma janela deslizante de mínimo deixa o cálculo em O(estacas × alturas).
4. Corte e aterro de cada estaca = |delta| × largura × metade dos vãos vizinhos.
