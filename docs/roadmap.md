# Roadmap

## Feito

- [x] Núcleo em C: amostragem multi-resolução com fase aleatória e jitter por amostra, semente, reaproveitamento de amostras
- [x] A\* com 16 direções e custo ponderado (distância, terra, rampa, curva, solo, travessia de quinas)
- [x] Corredor adaptativo (relevo) e re-alargamento quando o nível fino descobre obstáculo
- [x] Suavização do eixo, estacas, greide ótimo por programação dinâmica, volumes de corte e aterro
- [x] Simulador com terreno sintético (imagens e CSV) e testes automáticos
- [x] DLL: ponte Luau, cálculo em thread própria, painel ImGui com sliders, planta e perfil, teclas
- [x] Script Luau: amostragem por tick, estacas 3D, gauge de corte e aterro, terraplenagem estaca a estaca
- [x] Sugestões: pontos obrigatórios (rota em trechos), pontos de preferência, áreas proibidas ou caras
- [x] Mini mapa clicável com relevo, prévia colorida por corte e aterro, zoom e arraste
- [x] Semente editável, "nova a cada cálculo", projeto salvo e carregado (determinismo conferido nos testes)
- [x] Estacas, linha da estrada e seta desenhadas no mundo pela DLL; terreno lido sem carrinho (builds `25c710534b58` e `8bc760ee0dcf`)
- [x] Painel em três etapas (marcar, ajustar, construir), com modelos prontos, desfazer e larguras que cabem em qualquer tela
- [x] Andamento da obra: a estaca fica pronta sozinha quando o chão chega à altura
- [x] Cortar primeiro, aterrar depois: greide e caminho que deixam a sobra de terra antes do aterro
- [x] Altura da estrada no início, no fim e nos pontos de passagem; subida máxima respeitada até a última estaca
- [x] Ajustes com nomes de uso (trilha, comum, caminhão pesado), recálculo automático e ajustes guardados entre jogos

## Próximo

- [x] Varas de marcação do próprio jogo fincadas nas estacas, na altura da estrada (`planting.cpp`, `sticks.cpp`)
- [x] Painel, estacas na tela e andamento da obra testados no jogo (0.1.0 Alpha)
- [x] Varas fincadas pelo painel no jogo (0.1.1 Alpha)
- [ ] Tipo de solo no build `8bc760ee0dcf`
- [ ] **Testar no jogo:** multiplayer, nomes dos materiais em `terrain.material`, campos `[scripts]` do formato 2, desempenho real de `terrain.height`
- [ ] Item "GPS de topografia" pronto no formato 2 do jogo (modelo simples)
- [ ] Arrastar pontos já marcados no mini mapa; reordenar os pontos obrigatórios
- [ ] Clicar numa estaca no perfil e destacá-la no mundo
- [ ] Mostrar várias alternativas ao mesmo tempo no painel e escolher uma
- [x] Volume com a inclinação lateral do terreno, relevo lido entre os pontos e margem da borda do mapa (0.1.1 Alpha)
- [ ] Seção transversal: taludes de corte e aterro
- [ ] Curvas horizontais com raio mínimo (clotoides ou arcos) no lugar do Chaikin
- [ ] Terraplenagem em vários raios ao longo da largura (estradas com mais de 24 m) e entre estacas
- [ ] Usar `world.jobs()` como destino ("ligar a estrada ao serviço")
