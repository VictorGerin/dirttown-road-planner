# Roadmap

## Feito

- [x] Núcleo em C: amostragem multi-resolução com fase aleatória e jitter por amostra, semente, reaproveitamento de amostras
- [x] A\* com 16 direções e custo ponderado (distância, terra, rampa, curva, solo, travessia de quinas)
- [x] Corredor adaptativo (relevo) e re-alargamento quando o nível fino descobre obstáculo
- [x] Suavização do eixo, estacas, greide ótimo por programação dinâmica, volumes de corte e aterro
- [x] Simulador com terreno sintético (imagens e CSV) e testes automáticos
- [x] DLL: ponte Luau, cálculo em thread própria, painel ImGui com sliders, planta e perfil, teclas
- [x] Script Luau: amostragem por tick, estacas 3D, gauge de corte e aterro, terraplenagem estaca a estaca

## Próximo

- [ ] **Testar no jogo:** nomes dos materiais em `terrain.material`, campos `[scripts]` do formato 2, desempenho real de `terrain.height`
- [ ] Item "GPS de topografia" pronto no formato 2 do jogo (modelo simples)
- [ ] Salvar e carregar o plano com `store` (o plano sobrevive a reiniciar o jogo)
- [ ] Pontos intermediários obrigatórios (A → P1 → P2 → B)
- [ ] Mostrar várias alternativas ao mesmo tempo no painel e escolher uma
- [ ] Seção transversal: taludes de corte e aterro, volume com a inclinação lateral do terreno
- [ ] Balancear corte e aterro (bota-fora mínimo) no greide
- [ ] Curvas horizontais com raio mínimo (clotoides ou arcos) no lugar do Chaikin
- [ ] Terraplenagem em vários raios ao longo da largura (estradas com mais de 24 m) e entre estacas
- [ ] Usar `world.jobs()` como destino ("ligar a estrada ao serviço")
