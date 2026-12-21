# Interface no jogo

O painel abre com `F7` e tem três etapas, sempre com o mini mapa em cima: **1 Marcar → 2 Ajustar → 3 Construir**.

A pé, bastam quatro teclas:

| Tecla | Faz |
|---|---|
| `Ctrl+J` | marca o próximo ponto onde você está: primeiro o início, depois o fim. Com os dois marcados, começa uma estrada nova |
| `Ctrl+L` | planeja |
| `Ctrl+H` | mostra e esconde as estacas |
| `F7` | abre o painel |
| `Alt` (segurar) | usa o mouse no painel |

Com o painel aberto a câmera continua livre. O mouse só aparece, e só clica no painel, enquanto `Alt` está apertado. Se você
estiver digitando um texto ou arrastando um controle, pode soltar o `Alt`: a câmera volta quando terminar (`Enter` no texto).
Com `Alt` apertado, `F7` não fecha o painel: solte antes ou clique no X.

## 1 Marcar

- **Botão grande:** marca o início aqui, depois o fim aqui; com os dois marcados, vira **Planejar a estrada**.
- **Ou no mapa:** escolha o que marcar e clique.

| Botão | Faz | A pé (opcional) |
|---|---|---|
| Inicio / Fim | as pontas da estrada | `Ctrl+J` (`Ctrl+K` muda só o fim) |
| Passar | ponto **obrigatório**: a rota vira A → P1 → P2 → … → B, na ordem em que foram marcados | `Ctrl+P` |
| Preferir | círculo que **atrai** a estrada (força de 0,1 a 0,9, cheia na metade interna do raio) | `Ctrl+O` |
| Evitar | círculo **proibido** ou, sem "Proibido", só mais caro | `Ctrl+I` |
| Apagar | apaga a sugestão mais próxima do clique (o botão direito faz o mesmo) | `Ctrl+Backspace` |

- **Desfazer:** volta as últimas 50 mudanças nas marcas, uma a uma, inclusive "Limpar sugestoes" e as marcas trocadas
  ao carregar um projeto.
- **Preferência não é obrigação:** se chegar ao círculo exigir atravessar uma crista de rocha, a estrada pode
  ignorá-lo. Para garantir a passagem, use **Passar**.
- **Opcoes do mapa:** a área lida (de 256 a 2048 m), ler de novo em volta de você e centralizar.

## 2 Ajustar

- **Resumo** logo abaixo do mapa: comprimento, corte e aterro.
- **Para que serve a estrada:** Trilha, Comum ou Caminhão pesado. Muda largura, subida máxima e limite de corte juntos.
- **Largura** e **subida máxima**, com a explicação de quantos metros ela sobe.
- **Evitar cortes fundos** (vem ligado, 0,5 m): espalha a terra e desvia para não abrir vala. Só passa do limite onde a
  subida máxima ou a altura de uma marca obriga. O resultado mostra o corte mais fundo e o aterro mais alto.
- **Altura da estrada em cada marca:** de 5 m abaixo a 5 m acima do chão, para o início, o fim e cada ponto "Passar".
  Zero segue o chão. Outro valor vira uma altura fixa: cavar ali não a muda. No mundo, uma cruz mostra a altura. Se a
  subida máxima não deixar chegar lá, o resultado diz quanto faltou. Mover a marca volta a altura para o chão.
- **O que importa mais:** Curta, Equilibrada ou Menos terra.
- **Curvas:** Livres, Normais ou Suaves. **Rocha e lama:** Tanto faz, Evitar ou Fugir.
- **Cortar primeiro, aterrar depois** (vem ligado): prefere a estrada em que a terra que sobra aparece antes do buraco,
  para o trator só empurrar para a frente. Pode cortar um pouco mais no começo ou desviar o caminho.
- **Recalcular sozinho ao mudar** (vem ligado): com uma estrada pronta, cada mudança nesta etapa refaz o cálculo quando
  você solta o mouse. A linha "Antes" mostra o resultado anterior, para comparar.
- **Voltar ao padrão:** desfaz os ajustes; as marcas ficam.
- **Terra no caminho:** o resultado diz se a terra de trás basta, ou quantos m³ faltam e perto de qual estaca.
- **Comecar pelo outro lado:** aparece quando construir do fim para o início deixa faltar menos da metade. Troca as
  pontas e planeja de novo; **Desfazer** volta.
- **Tentar outro caminho:** calcula de novo com outra semente.
- **Distancia da borda do mapa:** quantos metros sobram entre o lado da pista e o fim do mapa (0 a 50).
- **Avancado:** cálculo rápido ou detalhado, distância entre estacas, ajustes finos, semente e a medição em volta de cada
  lugar (0 a 128 pontos, até a borda da estrada ou até o próximo ponto, espalhamento e lugares testados por célula).
- Se você mudar algo depois do cálculo, o painel avisa que é preciso planejar de novo.

## 3 Construir

- **Próxima estaca:** a mais perto que ainda falta, a distância até ela e quanto cortar ou aterrar.
- **De onde vem a terra:** se é para cortar e empurrar para a frente, se o aterro usa o corte de trás ou se falta terra.
- **Fincar as varas:** finca uma vara de marcação do próprio jogo em cada estaca, já na altura da estrada, numa cor
  vazia. Escolha essa cor no jogo e use o "Hold grade" do buldôzer para seguir. **Tirar as varas** leva só as do mod.
  Até 256 varas por cor: em estrada longa, aumente a distância entre estacas. As varas ficam salvas com o jogo.
- **Prontas:** uma estaca fica pronta sozinha quando o chão chega a 10 cm da altura dela. A seta pula as prontas.
- **Perfil:** o chão (marrom) e a estrada (vermelho), com a área entre eles pintada (vermelho = corte, azul = aterro).
  Passe o mouse para ver cada estaca.

## Mini mapa

- **Mostra:** o relevo, você (círculo branco), o início (A) e o fim (B), as sugestões, o traçado (vermelho é corte,
  azul é aterro, verde está na altura), as estacas prontas (ponto verde) e a seta até a próxima.
- **Mouse:** a roda dá zoom e o botão do meio arrasta. O clique só marca na etapa 1; nas outras, arrasta o mapa.

## No mundo 3D

Uma haste em cada estaca, do chão até o greide, com o corte ou aterro que falta; a linha do eixo e as duas bordas da
estrada pronta; e uma seta amarela no alto da tela que aponta para a próxima estaca que falta. Os números acompanham o
terreno enquanto você cava. O desenho fica por cima da imagem: as estacas aparecem também através de morros.

## Tamanho da tela

O painel nunca é maior que a tela nem sai dela. Os botões dividem a linha enquanto o texto cabe e descem para a próxima
quando não cabe. Em tela baixa, o conteúdo rola e as etapas ficam fixas no alto.

## Semente (determinismo)

- **Mesmo resultado:** mesma semente + mesmos pontos e sugestões + mesmos pesos + mesmo terreno = **mesmo traçado,
  as mesmas estacas, o mesmo greide**. Os testes conferem isso (`semente 1234: rota identica`).
- **Campo da semente** (etapa 2, "Avancado"): você digita o número que quiser.
- **"Tentar outro caminho":** soma 1 à semente e calcula de novo.
- **"Sortear a cada calculo":** sorteia uma semente a cada vez. O número sorteado fica no campo da semente:
  anote-o para repetir aquele traçado.
- **Trechos:** com pontos obrigatórios, o trecho *k* usa a semente + *k* × 1000003, o que também é determinístico.
- **O terreno conta:** se ele mudou (alguém cavou), as alturas mudam e o resultado também pode mudar.

## Projeto

Os ajustes da etapa 2 ficam guardados sozinhos para o próximo jogo, em `mods\road_planner\settings.txt`. O projeto guarda
também as marcas.

Fica no fim de todas as etapas, em "Projeto: salvar e carregar".

- **"Salvar"** grava em `Dirt Town\mods\road_planner\projects\<nome>.txt`:
  - a semente e os pesos;
  - o início e o fim, com as alturas;
  - todas as sugestões.
- **Projetos antigos** (antes da 0.5) abrem com "Cortar primeiro" desligado, para repetir o mesmo traçado.
- **"Carregar"** restaura tudo isso. É só clicar em **Planejar a estrada** para refazer o mesmo traçado.
- **Formato:** texto simples, uma chave por linha. Dá para editar à mão ou compartilhar com outro jogador:

```text
version=1
seed=1234
balance=0.500000
grade_ideal=0.090000
grade_max=0.120000
...
a=80.0000,120.0000
b=930.0000,900.0000
guide=0,700.0000,350.0000,0.0000,0.0000      (tipo, x, z, raio, forca: 0 passar, 1 preferir, 2 evitar)
guide=1,430.0000,60.0000,90.0000,0.8500
guide=2,600.0000,700.0000,90.0000,0.0000     (forca 0 = proibido)
```
