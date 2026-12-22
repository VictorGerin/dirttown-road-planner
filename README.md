# Dirt Town Road Planner

**Versão 0.1.2 Alpha** · mod para **Dirt Town** que planeja uma estrada entre dois pontos e mostra no jogo onde cortar e onde aterrar.

> *English:* a Dirt Town mod that plans a road between two points over the real terrain (weighted A\*, multi-resolution
> sampling, optimal grade line), smooths the centre line into a C2 cubic spline with a minimum radius, shows stakes, cut and fill and the site's machines, and can plant the game's own grade sticks so
> the bulldozer's *Hold grade* follows the road. Needs Dirt Town Mod Loader 4.x. UI in Portuguese.

![Traçado equilibrado no terreno sintético](docs/img/plano_equilibrado.png)

## O que ele faz

- **Planeja a estrada** pelo relevo de verdade: evita morros, rampas fortes, curvas fechadas e solo ruim, com pesos que você ajusta.
- **Curvas de estrada de verdade:** o eixo é uma spline cúbica contínua (C2), sem degraus de grade, com raio mínimo ajustável (padrão 15 m).
- **Mini mapa clicável:** com o norte para cima como no mapa do jogo e as máquinas do site. Marque início, fim, pontos obrigatórios, pontos de preferência e áreas a evitar.
- **Altura da estrada:** escolha a altura no início, no fim e em cada ponto de passagem; a subida máxima é respeitada.
- **Estacas no mundo:** hastes, linha da estrada e uma seta até a próxima estaca, com o corte ou aterro de cada uma, atualizados enquanto você cava.
- **Andamento da obra:** cada estaca fica pronta sozinha quando o chão chega a 10 cm da altura certa.
- **Varas de marcação do jogo:** um botão finca uma vara do próprio jogo em cada estaca, já na altura da estrada. Escolha essa cor no buldôzer e ligue o *Hold grade*.
- **Terra no sentido da obra:** prefere cortar antes e aterrar depois, para o trator só empurrar para a frente.
- **Só a DLL:** lê o terreno e as máquinas direto do jogo, sem script Luau nem carrinho; planeja a pé.
- **Repetível:** a mesma semente gera o mesmo traçado; projetos podem ser salvos e carregados.

![Traçado com sugestões](docs/img/plano_sugestoes.png)

*Terreno sintético do simulador: um ponto obrigatório (anel preto), um de preferência (verde) e uma área proibida (vermelho).*

## Estado (Alpha)

| Parte | Situação |
|---|---|
| Planejamento, painel, mini mapa, estacas no mundo | Funcionando no jogo |
| Varas de marcação do jogo | Fincadas no jogo pelo painel; ainda em teste |
| Leitura do terreno, máquinas, estacas e varas | Só nos builds do jogo da [tabela de versões](#versões). Em outro build o mod avisa no log e essas partes desligam |
| Multiplayer | Não testado. O plano é só de quem calcula |

## Versões

| Dirt Town | Build do jogo | Mod Loader | Road Planner |
|---|---|---|---|
| 0.2.0, desde 20/12/2026 | `8bc760ee0dcf` (Steam 27535554) | 4.0.6 com o [PR 10](https://github.com/veilednet/DirtTownModLoader/pull/10) ¹ | **0.1.2 Alpha** |
| 0.2.0, anterior | `25c710534b58` (Steam 27366926) | 4.0.1 a 4.0.6 | 0.1.1 Alpha ² |

¹ Em 21/12/2026 o Mod Loader oficial (4.0.6) ainda não reconhece esse build e não carrega a DLL do mod. O suporte está no
[PR 10](https://github.com/veilednet/DirtTownModLoader/pull/10), ainda não aceito: até sair uma versão oficial com ele, é preciso
compilar o loader a partir do PR.
² A 0.1.2 só lê as máquinas no build novo e não foi testada no antigo. Nele, use a 0.1.1 (precisa do script Luau e do Luau estendido).

O build aparece na segunda linha de `Dirt Town\mods\modloader.log`, depois de `game: Dirt Town`. No build `8bc760ee0dcf` o mod ainda não
lê o tipo de solo: rocha e lama contam como terra comum.

**Faça backup do save** antes de usar as varas: as mudanças ficam gravadas no jogo.

## Instalar

1. Instale o [Dirt Town Mod Loader](https://www.nexusmods.com/dirttown/mods/87) indicado para o seu build na [tabela de versões](#versões).
2. Baixe `road_planner-0.1.2-alpha.zip` em [Releases](../../releases).
3. Extraia a pasta `road_planner` dentro de `Dirt Town\mods\`. Fica assim:

   ```text
   Dirt Town\mods\road_planner\mod.toml
   Dirt Town\mods\road_planner\road_planner.dll
   ```
4. Abra o jogo. Em `Dirt Town\mods\modloader.log` deve aparecer `road_planner: pronto`.

Se vier de uma versão antiga, pode apagar a pasta `scripts\`. Detalhes: [docs/instalacao.md](docs/instalacao.md).

## Usar

1. Aperte **F7** para abrir o painel. Segure **Alt** para usar o mouse; sem Alt, a câmera fica livre.
2. **1 Marcar:** clique no mini mapa o início e o fim, ou ande até lá e aperte `Ctrl+J` em cada ponto.
3. **2 Ajustar:** escolha um modelo (trilha, comum, caminhão pesado), mexa nos pesos e no raio mínimo de curva ou peça outro caminho.
4. **3 Construir:** siga a seta amarela até a próxima estaca e corte ou aterre o que ela pede. Se quiser, aperte **Fincar as varas**.

| Tecla (padrão) | Ação |
|---|---|
| `F7` | abre e fecha o painel |
| `Alt` (segurar) | mouse no painel |
| `Ctrl+J` | marca onde você está: primeiro o início, depois o fim |
| `Ctrl+K` | muda só o fim |
| `Ctrl+P` / `Ctrl+O` / `Ctrl+I` | ponto obrigatório / de preferência / área a evitar onde você está |
| `Ctrl+Backspace` | remove a sugestão mais próxima |
| `Ctrl+L` | calcula |
| `Ctrl+H` | mostra e esconde as estacas no mundo |

As teclas mudam nas configurações do Mod Loader. Tudo sobre o painel: [docs/interface.md](docs/interface.md).

## Como funciona

```mermaid
flowchart LR
    A[Início e fim] --> B[Lê o relevo: grade grossa, depois fina só no corredor]
    B --> C[A* com custo: distância, terra, rampa, curva, solo]
    C --> S[Eixo: spline cúbica C2 com raio mínimo]
    S --> D[Greide ótimo: menos corte e aterro]
    D --> E[Estacas, seta e varas no jogo]
```

- **Amostragem multi-resolução com jitter:** grade de 32 m, depois 16, 8 e 4 m só perto do traçado. A posição das amostras depende da semente.
- **Eixo em spline:** Douglas-Peucker tira os degraus da grade (tolerância de 0,5 m) e uma spline cúbica natural passa pelos pontos que sobram; trechos com raio abaixo do mínimo são alisados. Detalhes em [arquitetura](docs/arquitetura.md#eixo-da-estrada).
- **Greide por programação dinâmica:** a linha de altura que minimiza corte + aterro sem passar da rampa máxima.
- O cálculo roda em outra thread; o jogo não trava.

Mais: [arquitetura](docs/arquitetura.md) · [amostragem](docs/amostragem.md) · [função de custo](docs/custo.md) · [o que o jogo oferece](docs/api-jogo.md).

## Compilar

Precisa do Visual Studio 2022 ou mais novo, com "Desenvolvimento para desktop com C++".

```bat
build.bat              :: núcleo, simulador e testes
tools\fetch_sdk.bat    :: baixa o SDK do Mod Loader em third_party\
build.bat mod          :: também a DLL (mod\road_planner\road_planner.dll) e o teste do painel
tools\test_sticks.bat  :: função das varas do próprio jogo, fora do jogo (precisa do Dirt Town instalado)
```

O CI do GitHub compila e roda os testes a cada push.

### Simulador

Planeja num terreno sintético de 1 km² e gera imagens e CSV, sem o jogo:

```bat
mkdir out
build\rp_sim.exe --alts 3 --balance 0.5 --out out
build\rp_sim.exe --balance 0.5 --via 700,350 --prefer 430,60,90,0.85 --avoid 600,700,90,0 --out out
```

| Opção | Padrão | O que faz |
|---|---|---|
| `--balance` | — | 0 = estrada mais curta, 1 = menos terraplenagem |
| `--seed`, `--alts` | 1, 1 | semente inicial e quantas alternativas |
| `--gmax`, `--gideal` | 0.12, 0.09 | rampa máxima e ideal (fração) |
| `--curve` | 1.5 | peso das curvas |
| `--coarse`, `--fine` | 32, 4 | célula da grade grossa e da final (m) |
| `--jitter` | 0.8 | quanto cada amostra se move na célula (0 a 1) |
| `--points` | 16 | alturas lidas em volta de cada ponto (0 = só o ponto) |
| `--reach` | 0 | limite: 0 = borda da estrada, 1 = próximo ponto |
| `--spread` | 0.5 | desvio-padrão, fração do limite |
| `--spots` | 4 | lugares testados por célula grande |
| `--check`, `--rounds` | 1, 10 | metros entre as leituras ao longo de cada caminho e quantos caminhos ler por nível (0 = nenhum) |
| `--ground` | 0.25 | metros entre as leituras da estrada pronta (0 = só as estacas) |
| `--bumps M` | 0 | morrinhos de até uns 2×M metros no terreno |
| `--edge M` | — | liga a borda do mapa (0 a 1024 m), com margem de M metros |
| `--road` | 0 | 1 = põe uma estrada antiga de 6 m no terreno |
| `--budget` | 300 | alturas lidas por tick |
| `--ax --az --bx --bz` | 80 120 930 900 | início e fim |
| `--terrain` | 7 | semente do terreno |
| `--via X,Z` | — | ponto obrigatório (repita, na ordem) |
| `--prefer X,Z,R,F` | — | ponto de preferência: raio R, força F (0,1 a 0,9) |
| `--avoid X,Z,R[,C]` | — | área a evitar: C = 0 proibida, C > 0 custo extra por metro |

## Estrutura

| Pasta | O que tem |
|---|---|
| `core/` | O planejador em C puro, sem dependências ([rp.h](core/include/rp.h)) |
| `mod/src/` | A DLL (C++): painel, mini mapa, estacas, varas, leitura do terreno e das máquinas |
| `mod/road_planner/` | O pacote do mod: `mod.toml` e DLL |
| `sim/` | Simulador com terreno sintético |
| `tests/` | Testes do núcleo, da projeção, do painel e das varas |
| `docs/` | Documentação e [roadmap](docs/roadmap.md) |

## Aviso

Mod de fã, sem ligação com os criadores de Dirt Town. Parte do mod lê a memória do jogo em endereços achados por
engenharia reversa de um build específico; o mod confere o build e os bytes antes e desliga essas partes se não baterem.
Use por sua conta, com backup do save.

## Licença

[MIT](LICENSE). Usa o SDK do [Dirt Town Mod Loader](https://github.com/veilednet/DirtTownModLoader) (MIT) e
[Dear ImGui](https://github.com/ocornut/imgui) (MIT), baixados na compilação.
