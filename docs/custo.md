# Função de custo

Cada passo do A\* entre dois nós *u* → *v*, de comprimento *d* e desnível *Δh*, custa:

```
custo = w_dist  · d
      + w_terra · solo · ½ · excesso · max(d, excesso / rampa_max)     (excesso = |Δh| − rampa_max · d, se > 0)
      + w_rampa · d · ((min(s, rampa_max) − rampa_ideal) / (rampa_max − rampa_ideal))²   (s = |Δh| / d, se s > ideal)
      + w_curva · célula · (ângulo / 45°)²
      + w_solo  · d · (solo − 1)                                       (se solo > 1)
      + travessia (passos diagonais e em L)
      + w_terra · solo · d · (área lateral / largura + rugosidade)     (média dos dois nós)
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
| Nivelar de lado | usar chão já plano, como uma estrada pronta | com inclinação lateral *t*, largura *w* e eixo a *h* do chão, a área é t · (w/2 − h/t)², metade corte e metade aterro |
| Travessia | não "furar" quinas | um passo diagonal passa entre dois outros nós: se algum deles está muito acima ou abaixo da reta entre as pontas, cobra como terra (peso ½) |

## As barras do painel

| Barra | Parâmetro |
|---|---|
| **Curta ↔ Menos terra** | `rp_params_balance(b)`: `w_dist = 0,05 + 0,95·(1−b)`, `w_terra = 3·b`. `w_dist` nunca chega a 0, para o A\* continuar rápido |
| Subida máxima | `grade_max` (12 %): limite firme do greide |
| Subida sem custo (% da máxima) | `grade_ideal` (75 % da máxima: 9 %) |
| Quanto evitar subidas fortes | `w_grade` (4) |
| Curvas: Livres, Normais, Suaves | `w_curve` (0,5, 1,5, 4) |
| Rocha e lama: Tanto faz, Evitar, Fugir | `w_soil` (0, 0,5, 2) |
| Evitar cortes fundos | `depth_max` (0,5 m; 0 = desligado) |
| Cortar primeiro, aterrar depois | `w_haul` (1 ligado, 0 desligado) |
| Largura | `road_width` (6 m): entra nos volumes |
| Cálculo: Rápido, Normal, Detalhado | `cell_fine` (8, 4, 2 m) |
| Distância entre estacas | `station_spacing` (até 20 m) |

Os modelos de estrada mudam largura, subida máxima e limite de corte: Trilha (4 m, 18 %, 0,5 m), Comum (6 m, 12 %,
0,5 m) e Caminhão pesado (8 m, 8 %, 1 m).

## Greide (perfil vertical)

O A\* só estima a terra passo a passo. Depois que o eixo está pronto:

1. O eixo é suavizado (Chaikin, 2 passadas). Vértices em terreno acidentado não são cortados, para a curva não
   invadir a quina de um obstáculo.
2. Estacas são marcadas em vãos iguais de até `station_spacing` em cada trecho (um vão curto no fim viraria um degrau) e a altura de cada uma é lida no jogo.
3. Uma **programação dinâmica** escolhe a cota do greide em cada estaca, com passos de `grade_step` (5 cm). Ela
   minimiza Σ |greide − terreno| com |greide[i+1] − greide[i]| ≤ rampa_max × espaçamento, e as pontas presas no
   terreno ou na altura escolhida (`h_start`, `h_end`, `rp_guide.height`). Se a rampa não deixa chegar lá, para na altura
   mais próxima e `off_mark` diz quanto faltou. O A\* não olha essas alturas: só o greide. Uma janela deslizante de mínimo deixa o cálculo em O(estacas × alturas).
4. Corte e aterro somam cada leitura do chão entre as estacas (uma a cada 0,25 m) contra a reta de uma estaca à outra, mais a terra para nivelar a pista de
   lado a lado (`side`).

## Evitar cortes fundos

Só com o volume, um corte de 3 m num lugar custa igual a 30 cm em dez lugares. Com `depth_max` = *m*, cada metro de
estrada com profundidade *d* custa, no greide de toda a rota:

```
d + d²/(2m) + 10·(d − m) + 10·(d − m)²/m        (os dois últimos só acima de m)
```

Assim vale mais espalhar o corte e o aterro do que abrir uma vala, inclusive para juntar terra. É um limite macio: a
rampa máxima e as pontas no terreno continuam valendo. Estaca mais de 10 cm além do limite também faz o A\* procurar
outro caminho. A profundidade é a do eixo: num terreno inclinado de lado, a borda de cima da pista corta mais.

## Cortar primeiro, aterrar depois

O trator só empurra a terra que já alcança. Se o aterro vem antes do corte, a terra está do outro lado de um trecho
ainda sem estrada. Por isso o greide também olha a **sobra**: corte menos aterro, somados do início até cada estaca.

- **Sobra positiva:** há terra atrás para empurrar. Custa quase nada (1/2000 por metro).
- **Sobra negativa:** falta terra. Cada m³ que falta por 20 m custa o mesmo que mover 1 m³ (1/20 por metro).
- **Falta no fim:** a terra teria de vir de fora, e cada m³ custa mais 2.

O total (terra movida + transporte) é convexo. A busca repete a programação dinâmica com o custo do transporte trocado
pela sua inclinação e anda em direção a cada resposta enquanto melhora (gradiente condicional). Os pontos obrigatórios
continuam na altura do terreno.

Se ainda faltarem mais de 12 m³ (10 cm numa estaca, com os valores padrão), os aterros sem terra ficam mais caros e o A\*
procura outro caminho, até 3 vezes no total. Fica o de menor custo, que pode ser o primeiro. O cálculo não promete falta zero: às vezes a
rampa ao pé do primeiro morro já precisa de terra.

O resultado traz a maior falta no sentido escolhido (`missing`) e a da mesma linha construída do fim para o início
(`missing_back`). Os volumes não contam empolamento (a terra solta ocupa mais espaço que a firme) nem a terra que escapa
pelos lados da lâmina.
