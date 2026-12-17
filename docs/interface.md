# Interface no jogo

O painel abre com `F7`. O fluxo é: **marcar → planejar → ver a prévia → ajustar → planejar de novo**, até gostar.
Só então, se quiser, terraplenar.

## Mini mapa

- **Leitura do relevo:** ao abrir o painel pela primeira vez, o mod lê o relevo em volta de você, numa grade de
  96 × 96 pontos (com a área padrão de 1024 m, um ponto a cada 10,7 m).
  - As alturas passam pela mesma fila de leitura do planejador, com prioridade, e levam cerca de meio segundo.
  - **"Ler mapa em volta de mim"** lê de novo, centrado onde você está, com a área do slider (de 256 a 2048 m).
- **O que aparece no mapa:**
  - o relevo sombreado;
  - a sua posição (círculo branco);
  - o início (A, verde) e o fim (B, vermelho);
  - as sugestões;
  - a prévia do traçado, colorida trecho a trecho: vermelho é corte, azul é aterro e verde está no greide (mais forte = mais fundo);
  - as amostras do planejador, se marcar "Mostrar amostras".
- **Mouse:**
  - clique esquerdo usa a ferramenta escolhida;
  - clique direito apaga a sugestão mais próxima;
  - a roda dá zoom em volta do cursor;
  - o botão do meio arrasta o mapa.
- **Coordenadas:** as do cursor aparecem no canto do mapa.

### Ferramentas

| Botão | Faz | A pé (tecla padrão) |
|---|---|---|
| Inicio | marca A | `Ctrl+J` |
| Fim | marca B | `Ctrl+K` |
| Passar | ponto **obrigatório**: a rota vira A → P1 → P2 → … → B, na ordem em que foram marcados | `Ctrl+P` |
| Preferir | círculo que **atrai** a estrada: dentro dele os passos ficam mais baratos (até a "força", de 0,1 a 0,9, cheia na metade interna do raio) | `Ctrl+O` |
| Evitar | círculo **proibido** ou, sem "Proibido", só mais caro | `Ctrl+I` |
| Apagar | apaga a sugestão mais próxima do clique | `Ctrl+Backspace` (a mais próxima de você) |

- **Raio e força:** os sliders que aparecem com as ferramentas Preferir e Evitar valem para os novos círculos, tanto
  no mapa quanto a pé.
- **Preferência não é obrigação:** se chegar ao círculo exigir atravessar uma crista de rocha, a estrada pode
  ignorá-lo. Para garantir a passagem, use **Passar**.
- **No mundo 3D:** o início, o fim e as sugestões aparecem como marcadores ("INICIO", "PASSAR AQUI",
  "EVITAR (r 60 m)"), os 8 mais próximos de você.

## Prévia

- **Perfil:** o terreno (marrom) e o greide (vermelho), com a área entre eles pintada (vermelho = corte, azul =
  aterro). Passe o mouse sobre ele para ver a estaca, o terreno, o greide e o corte ou aterro.
- **Totais:** semente, comprimento, corte, aterro, rampa máxima e número de estacas.
- **No mundo 3D** (`Ctrl+H` ou "Estacas no mundo" esconde e mostra): uma haste em cada estaca, do chão até o greide, com
  o corte ou aterro que falta; a linha do eixo e as duas bordas da estrada pronta, na altura do greide; e uma seta
  amarela no alto da tela que aponta para a próxima estaca. Os números acompanham o terreno enquanto você cava. O
  desenho fica por cima da imagem: as estacas aparecem também através de morros.

## Semente (determinismo)

- **Mesmo resultado:** mesma semente + mesmos pontos e sugestões + mesmos pesos + mesmo terreno = **mesmo traçado,
  as mesmas estacas, o mesmo greide**. Os testes conferem isso (`semente 1234: rota identica`).
- **Campo "Semente":** você digita o número que quiser.
- **"Outra alternativa":** soma 1 à semente e calcula de novo.
- **"Nova a cada calculo":** sorteia uma semente a cada vez. O número sorteado aparece no resultado: anote-o para
  repetir aquele traçado.
- **Trechos:** com pontos obrigatórios, o trecho *k* usa a semente + *k* × 1000003, o que também é determinístico.
- **O terreno conta:** se ele mudou (alguém cavou), as alturas mudam e o resultado também pode mudar.

## Projeto

- **"Salvar"** grava em `Dirt Town\mods\road_planner\projects\<nome>.txt`:
  - a semente e os pesos;
  - o início e o fim;
  - todas as sugestões.
- **"Carregar"** restaura tudo isso. É só clicar em **Planejar** para refazer o mesmo traçado.
- **Formato:** texto simples, uma chave por linha. Dá para editar à mão ou compartilhar com outro jogador:

```text
version=1
seed=1234
balance=0.500000
grade_ideal=0.060000
grade_max=0.120000
...
a=80.0000,120.0000
b=930.0000,900.0000
guide=0,700.0000,350.0000,0.0000,0.0000      (tipo, x, z, raio, forca: 0 passar, 1 preferir, 2 evitar)
guide=1,430.0000,60.0000,90.0000,0.8500
guide=2,600.0000,700.0000,90.0000,0.0000     (forca 0 = proibido)
```
