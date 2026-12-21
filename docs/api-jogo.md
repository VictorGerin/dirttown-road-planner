# O que o jogo oferece (Mod Loader 4.x)

Resumo do estudo da documentação do [Dirt Town Mod Loader](https://github.com/veilednet/DirtTownModLoader)
(`docs/LUAU.md`, `docs/CODE_MODS.md`, `sdk/modloader.h`), loader 4.0.1, jogo 0.2.0. Os nomes conferem com a
documentação, mas **não foram testados no jogo**.

## Terreno (Luau, `extended luau = true`)

| Função | Uso aqui |
|---|---|
| `terrain.height(x, z)` | toda amostra do planejador |
| `terrain.material(x, y, z)` → nome, id | fator de solo (pergunte uns 0,2 m abaixo do chão) |
| `terrain.dig(x, z, raio, prof)` / `fill(...)` | — (corte ou aterro avulso) |
| `terrain.flatten(x, z, raio, cota)` | terraplenagem automática nas estacas |

- O raio vai até 12 m.
- O jogo aplica a mudança no tick seguinte.
- Mudanças muito grandes de uma vez podem ser descartadas (`ground: edit budget exceeded`).
- Mudar o terreno só funciona no host e no `step`.

## Mapa e site

| Função | Uso |
|---|---|
| `loader.player_pos()` (Luau) / `ml->PlayerPos(site, xyz)` (DLL) | marcar início e fim |
| `world.jobs()` | áreas de serviço do site (centro, tamanho, rotação, material): uma ideia futura é usar como destino |
| `world.machines()`, `world.nearest()` | — |
| `sites/<site>/<site>.toml` em `data.pack` | o mapa; `tools/dt_files.py` do loader extrai |

Coordenadas em metros: `x` e `z` no chão, `y` para cima.

## Marcação e tela

| Recurso | Onde | Limite |
|---|---|---|
| `loader.marker(id, x, y, z, texto)` | Luau | 32 ao mesmo tempo, só na tela do jogador; precisa ser renovado a cada tick |
| `loader.show`, `loader.gauge`, `loader.toast` | Luau | 16 linhas, 12 gauges |
| Dear ImGui 1.92.9 (`ML_FRAME`) + `sdk/paper.h` | DLL | janelas 2D; compilar com a mesma versão e o `imconfig_game.h` |
| `ml->Card`, `ml->Toast`, `ml->FreeMouse` | DLL | — |
| `store.get/set` | Luau | 1000 chaves por mod, 4000 caracteres por valor: dá para salvar o plano |

Não existe:

- **Objetos (props) criados durante o jogo:** eles só entram quando o site é montado. As varas de
  marcação são a exceção (fim desta página).

## O que a DLL lê direto do jogo (`mod/src/game_view.cpp`)

O Mod Loader não oferece posição de câmera nem terreno para DLLs. Estes endereços foram achados no executável e valem
**só para o build `25c710534b58`**; os do build `8bc760ee0dcf` estão na tabela `BUILDS` do mesmo arquivo. A DLL confere o build e os bytes antes de usar; em outro build ela desliga essa
parte e volta ao carrinho (`terrain.height`) e às marcas do loader. Nada é escrito na memória do jogo.

| O quê | Onde | Observação |
|---|---|---|
| Câmera | site + `0x34EC0` | olho (3 doubles); em +0x20 floats: yaw, pitch, campo de visão vertical (graus), roll, perto, longe |
| Direção | conta do próprio jogo (`0xE5EA0`) | frente = (sen yaw · cos pitch, sen pitch, −cos yaw · cos pitch); direita = (cos yaw, 0, sen yaw) |
| Altura do chão | `0xCBD930`: `float (site, float x, float z)` | fora do mapa devolve a altura da borda |
| Material do chão | `0xEDB090` (id) e `0xED8F10` (nome) | |
| Limites do mapa | site + `0x2C58` | x0, z0, largura, fundo, em células; célula em +`0x3A54` (0,25 m) |
| Páginas do terreno | site + `0x41C0` / `0x41D8` | versão que se tem / versão mais nova, por página de 32 × 32 células |

## DLL

- Os eventos usados aqui são `tick`, `frame`, `physics_step`, `draw_item`, `cab_screen` e `camera`.
- `ml->LuauFunction(mod, lib, nome, fn)` cria funções que todo script Luau recebe. É assim que nasce a tabela
  `roadplanner`.
- Compilar em 64 bits com `/MT` e `/EHa`.

## Varas de marcação (grade sticks), build `25c710534b58`

A API não as oferece, mas a DLL pode fincar e tirar varas pela mesma função que o jogo usa quando o jogador faz isso.
`tools\test_sticks.bat` chama essa função fora do jogo, num terreno vazio: rode depois de cada atualização do jogo.

| O quê | Onde |
|---|---|
| Grupos (8 cores) | `site+0x1610`, 32 bytes cada: estrada ou pátio (`+0`), próximo id (`+4`), início e fim da lista (`+8`, `+0x10`) |
| Vara (24 bytes) | `x`, `z`, altura da marca, altura do chão ao fincar, passos, id |
| Edição (28 bytes) | grupo, operação (0 fincar, 1 tirar, 2 passos, 3 estrada ou pátio, 4 esvaziar), id, estrada, passos, `x`, `z`, marca |
| Função | RVA `0x1170a20`, `bool (site, edição*)`: valida, e pede ao anfitrião quando o jogador é convidado |

- A marca é altura absoluta: é a altura do terreno pronto, a que o "Hold grade" segue.
- O jogo recusa vara perto demais de outra (de qualquer cor) e mais de 256 no mesmo grupo.
- A ordem de fincar não importa: o jogo liga as varas pela posição.
