# Compensação Automática — latência alinhada com um clique, no Logic Pro

**Compensação Automática** é um plugin Audio Unit para macOS que faz no Logic Pro o trabalho dos **Sample Delay ajustados à mão**. Com um clique ele mede quanto cada canal atrasa de verdade até a soma final (plugins do canal + buses + grupos) e coloca em cada canal o atraso que falta para todos chegarem juntos. Também alinha **retornos de efeito** e **buses paralelos** com o som seco.

**[⬇️ Baixar o instalador (página de Releases)](https://github.com/tiadbelemitapevi/compensacao-automatica/releases/latest)**

![Janela da Referência depois de medir](docs/tela-referencia.png)

---

## O problema que ele resolve

Plugins como limitadores com *lookahead*, EQs de fase linear, soothe, Trigger e outros têm **latência**: o som sai deles alguns milissegundos depois. Cada canal tem plugins diferentes e passa por buses e grupos diferentes, então cada um chega na soma com um atraso diferente. O resultado é **som desalinhado**: bumbo e baixo fora de fase, caixa "dobrada", vozes com efeito de pente.

Na mixagem ao vivo, muita gente desliga a compensação de latência do Logic e alinha tudo à mão com **Sample Delay** em cada canal. Para isso é preciso:

- descobrir a latência de cada plugin;
- somar o caminho de cada canal (plugins do canal + cada bus + cada grupo até a saída);
- calcular quanto falta para cada canal empatar com o mais lento;
- digitar esse valor em cada Sample Delay;
- e **refazer tudo** quando troca um plugin, muda um ajuste que mexe na latência ou muda o roteamento.

O **Compensação Automática** faz tudo isso sozinho.

## O que ele faz

- **Mede o caminho real de cada canal.** Não precisa saber a latência de nenhum plugin: ele mede o que o Logic realmente faz, com os plugins, buses e grupos do jeito que estão.
- **Ajusta todos os canais com um clique.** Cada canal recebe o atraso que falta para empatar com o caminho mais lento. A latência total fica igual à do alinhamento manual.
- **Alinha retornos de efeito e buses paralelos.** O reverb, o delay ou a compressão paralela ficam alinhados com o som seco de quem manda para eles.
- **Exato na amostra.** Ao vivo ele sincroniza pelos ciclos de áudio do Logic; na reprodução, pelo relógio de amostras do Logic.
- **Fica salvo no projeto.** Os atrasos são parâmetros do plugin. Dá para **desfazer** a última medição e ajustar qualquer canal à mão.
- **Avisa o que não deu para medir.** Canal mudo ou com fader em −∞, canal que chega por dois caminhos, retorno sem par, etc.

## Como funciona

São cinco funções no mesmo plugin, escolhidas no topo da janela:

```
Canal
  [Compensação · Canal] [plugins do canal ...] ─► fader ─► buses / grupos ─┐
        ▲ atraso do canal + ponto do ruído de teste                         │
                                                                            ▼
LIVE (aux onde tudo se soma)
  [Compensação · Referência] [plugins da LIVE ...] ─► saída
        ▲ mede quando o teste de cada canal chega

Aux de efeito ou bus paralelo
  [Compensação · Retorno: início] [reverb / compressor ...] [Compensação · Retorno: fim] ─► ...
        ▲ mede o que chega pelos envios                          ▲ atraso do retorno
```

- **Canal:** no **1º insert** de cada canal, no lugar do Sample Delay. No dia a dia ele é só o atraso. Na medição, é de onde sai o ruído de teste.
- **Referência:** no **1º insert do aux onde tudo se soma** (no template da igreja, a **LIVE**). É lá que fica o botão **Medir e ajustar tudo**. Só uma por projeto.
- **Retorno: início** e **Retorno: fim:** um par em cada aux de efeito ou bus paralelo, no **1º** e no **último** insert. O "início" mede o que chega pelos envios; o "fim" guarda o atraso do retorno.
- **Envios:** numa trilha que só manda envios para auxes que funcionam como canais (no template, o BAIXO-IN). Não mexe no som e não entra na conta; só mantém esses auxes rodando na medição.
- **Buses e grupos não precisam de nada:** a latência deles já entra na medição de cada canal que passa por eles.

**Na medição:** a saída da Referência fica muda, o som ao vivo dos canais é cortado e cada canal solta, um de cada vez, um ruído de teste curto (0,17 s). A Referência descobre, por correlação, exatamente quando o teste de cada canal chegou. Com isso calcula o caminho de cada um, acha o mais lento e manda o atraso certo para cada canal. Depois o som volta sozinho.

O Logic deixa de processar um aux quando não está chegando nada nele. Por isso, durante a medição, os plugins soltam um chiado inaudível (−96 dBFS) em vez de silêncio total: assim buses, retornos e a própria Referência continuam rodando, mesmo que as entradas estejam em silêncio.

## Instalação

1. Baixe o arquivo **`Compensacao-Automatica-x.y.z.pkg`** na [página de Releases](https://github.com/tiadbelemitapevi/compensacao-automatica/releases/latest).
2. **Feche o Logic Pro.**
3. Abra o `.pkg` e siga as telas. O instalador pede a senha do Mac.
4. Se o macOS disser que não pode abrir porque o desenvolvedor não foi identificado, abra **Ajustes do Sistema › Privacidade e Segurança**. Role até o aviso, clique em **Abrir Mesmo Assim** e abra o `.pkg` de novo.
5. Abra o Logic. O plugin aparece em **Audio Units › Keneth › Compensação Automática**.

**Requisitos:** macOS 11 ou mais novo, Mac com Apple Silicon ou Intel, e Logic Pro.

## Como montar (siga nesta ordem)

### Passo 1 — Desligue a compensação do próprio Logic

Em **Logic Pro › Ajustes › Áudio › Geral**, na parte **Latência de plug-ins**:

- **Compensação:** **Desativada**. Se ficar ligada, o Logic também atrasa os canais e a conta dobra.
- **Modo de monitoramento de baixa latência:** **desligado**. Ligado, o Logic desliga os plugins com latência nos canais monitorados, e os atrasos medidos deixam de valer.

### Passo 2 — A Referência, no aux onde tudo se soma

1. No aux onde a mixagem se soma (no template: **LIVE**), coloque o plugin no **1º insert**, antes de todos os outros.
2. No topo da janela, escolha a função **Referência**.

Use **uma** Referência por projeto. Canais que não passam por ela (por exemplo, um canal que sai direto numa saída separada) não entram no alinhamento.

### Passo 3 — Canal, no 1º insert de cada canal

1. Em cada canal, coloque o plugin no **1º insert**. Se ali havia um **Sample Delay** de alinhamento, troque pelo plugin.
2. A função **Canal** já é a padrão.
3. **Sample Delay de efeito** (Haas, dobra de estéreo, atraso proposital) fica **antes** da Compensação, no 1º insert, com a Compensação logo depois. Assim a medição não confunde esse atraso com latência.

Vale também para **auxes que funcionam como canais**. Exemplo do template: o BAIXO-IN só manda envios para três auxes (BAIXO-LO, BAIXO-HI, BAIXO-STR), cada um com seus plugins. Nesse caso o plugin vai **nos três auxes** como **Canal**. No BAIXO-IN vai mais uma Compensação, com a função **Envios**: ela não mexe no som, não entra na conta e, na medição, manda pelos envios o chiado inaudível que mantém os três auxes rodando mesmo com o baixo em silêncio. Ela não aparece na lista; a contagem da Referência mostra "1 envios". A monitoração (**I**) do BAIXO-IN precisa estar ligada.

### Passo 4 — Retornos de efeito e buses paralelos

**Qual aux precisa do par?** A regra é:

- **Paralelo** — o aux recebe uma **cópia** do som por um **envio**, e essa cópia volta a se somar com o original na Referência. **Precisa do par.** Exemplos: reverbs, delays, doubler, compressão paralela (COMP, BAT-COMP).
- **Em série** — a **saída** do canal vai para o bus e todo o som passa por ele, sem outra cópia por fora. **Não precisa de nada.** Exemplos: CAIXA-BUS, BAT-BUS, BAT+BAIX, VOCAL-BUS, ORQUESTRA.
- **Aux que recebe envio mas não volta para a Referência** (o MON, uma saída separada de gravação): não precisa do par, porque não tem som seco para alinhar com ele.
- **Aux que é o único caminho do som** (BAIXO-LO, BAIXO-HI e BAIXO-STR, alimentados pelo BAIXO-IN, que não sai na Referência): não existe cópia por fora, então ele leva a função **Canal** (veja o passo 3).

Se faltar o par num aux paralelo, o canal que manda para ele avisa em amarelo: **"DOIS CAMINHOS: falta o par de Retorno num aux paralelo?"**. Como o par mede está explicado em [Entendendo os auxes paralelos](#entendendo-os-auxes-paralelos-início-e-fim).

Em cada aux paralelo:

1. Plugin no **1º insert**, função **Retorno: início**.
2. Plugin no **último insert**, função **Retorno: fim**.
3. Os dois pegam o nome da trilha sozinhos e se encontram pelo nome. A janela mostra **"Par encontrado"**.
4. **Compressão ou saturação paralela:** na janela do **Retorno: fim**, ligue **Medir sozinho**. Assim ele mede também a latência dos plugins do próprio retorno.
5. **Reverb, delay, doubler:** deixe **Medir sozinho desligado**. Esses efeitos atrasam o som de propósito (pre-delay, eco), e isso não pode ser "corrigido". Se o efeito tiver latência conhecida, digite em **Latência dos plugins do efeito**; quase sempre é 0.

### Passo 5 — Medir

1. Confira que os canais estão sendo processados (ao vivo: com a monitoração **I** ligada, como no uso normal, ou com a trilha armada para gravação **R** e o **transporte parado**) e que estão com o **fader aberto e sem mute**. Qualquer nível serve, até −60 dB.
2. Abra a janela da **Referência** e clique em **Medir e ajustar tudo**.
3. Leia o aviso e clique em **Cortar o som e medir agora**.
4. Em alguns segundos (cerca de 0,35 s por canal) os atrasos são aplicados e o som volta. A lista mostra o resultado de cada canal.
5. **Salve o projeto** (ou **Salvar como Modelo**). Os atrasos ficam salvos.

> **Atenção:** durante a medição a transmissão fica muda e passa um ruído de teste pelos canais. **Meça antes da transmissão**, na passagem de som. Fones ou saídas que pegam o sinal antes da Referência (por exemplo, um PFL ligado) também ouvem o ruído.

### No template da igreja

| Função | Onde |
|---|---|
| **Referência** | **LIVE** (1º insert) |
| **Canal** | todos os canais de entrada que tinham Sample Delay no topo (bateria, caixas, guitarra, violão, teclados, vozes, BACKs, orquestra, PCs, AVULSO) e os auxes **BAIXO-LO**, **BAIXO-HI** e **BAIXO-STR** |
| **Envios** | **BAIXO-IN** (só para manter os auxes de baixo rodando na medição) |
| **Retorno: início + fim** (Medir sozinho **desligado**) | REV-VOZ, SLAP-DELAY, PING-PONG, REV-LONG, PLATE-VOZ, EF-BANDA, PLATE-BANDA, EF-BAT, EF-B-PLATE, EF-BACK |
| **Retorno: início + fim** (Medir sozinho **ligado**) | COMP, BAT-COMP |
| **Nada** | WESLEY (saída separada) e os buses/grupos: CAIXA-BUS, BAT-BUS, BAIXO-BUS, VOCAL-BUS, VOCAIS, AMB-ORQ, HARMONICS, BAT+BAIX, M-FXS, ORQUESTRA, MON |

## Entendendo os auxes paralelos (início e fim)

Num aux paralelo o mesmo som chega na Referência por **dois caminhos**, e os dois precisam chegar **no mesmo instante**. Se um chegar antes do outro, a soma vira filtro pente (som oco, "de lata"). Exemplo do template, o **BAT-COMP**:

- **Seco:** canal da bateria → BAT-BUS (e CAIXA-BUS, nas caixas), com os plugins dele → BAT+BAIX → LIVE.
- **Molhado:** canal da bateria → **envio** → BAT-COMP (compressor) → BAT+BAIX → LIVE.

**O que cada parte mede, na medição:**

1. Cada canal solta o seu ruído de teste, um de cada vez.
2. A **Referência** anota quando o ruído chegou pelo **seco**.
3. O **Retorno: início** (1º insert do aux) anota quando o mesmo ruído chegou pelo **envio**, na entrada do aux.
4. O **Retorno: fim** (último insert) solta o próprio ruído, e a Referência mede quanto tempo leva **da saída do aux até ela**.
5. Com **Medir sozinho** ligado, o início solta um ruído e o fim mede quanto os **plugins do próprio aux** atrasam (o compressor).

**A conta:**

> **atraso do retorno = seco − envio − saída do aux − plugins do aux**

Ou seja: quanto o seco ainda demora depois do ponto em que o envio sai, menos o que o molhado já gasta. Essa diferença vira atraso no **Retorno: fim**. Ele fica no último insert para atrasar só o molhado, depois do efeito, sem mexer no seco. Quando vários canais mandam para o mesmo aux, a conta é feita para cada um e vale o valor central. Se eles discordarem mais de 32 amostras, aparece o aviso **"secos diferentes"**.

**Exemplo real (BAT-COMP no template):** o resultado foi **atraso 0, efeito medido: 64**. Isso é um ajuste, só que o certo é zero: o seco gasta 64 amostras a mais nos plugins do BAT-BUS, e o molhado gasta 64 no próprio BAT-COMP. Como 64 = 64, os dois chegam juntos no BAT+BAIX e não sobra nada para atrasar.

**O que muda se você mexer:**

- Plugin com latência no **seco** (no BAT-BUS, por exemplo): na próxima medição, o retorno recebe esse atraso.
- Plugin com latência no **aux paralelo**, maior que a do seco: o molhado passa a chegar **depois** do seco. O plugin não consegue adiantar o molhado, então avisa **"o retorno já chega depois do seco: atraso 0"**. Aí é preciso tirar latência do paralelo ou pôr a mesma latência no seco.

**Por que "Medir sozinho" muda entre compressor e reverb:** a latência de um compressor é atraso de verdade e precisa entrar na conta, por isso fica **ligado**. Num reverb, delay ou doubler, o pré-delay e o eco são o próprio efeito; se fossem medidos como latência, o plugin os anularia. Por isso fica **desligado**.

## As janelas

### Referência

- **Contagem:** quantos canais e retornos com o plugin estão sendo processados agora.
- **Medir e ajustar tudo:** pede confirmação antes de cortar o som.
- **Desfazer a última medição:** volta todos os atrasos para como estavam antes.
- **Resumo:** o alvo (o caminho mais lento, em amostras e ms), qual canal é, e a sincronia usada ("exata, ao vivo" ou "exata, relógio do Logic").
- **Alvo guardado:** o alvo da última medição fica salvo. Se algum canal não puder ser medido (mudo, fader em −∞), o alvo **não diminui**: assim os canais não medidos, que ficam com o atraso de antes, continuam alinhados com os outros. Canal com **Ajuste automático desligado** que não pôde ser medido conta do mesmo jeito. Quando todos os canais são medidos, o alvo pode diminuir (menos latência). Dá para digitar o valor à mão; no template da igreja ele começa em 2477, o maior caminho (o mesmo valor que já estava nos Sample Delay dos PCs).
- **Lista:** cada plugin do projeto, com o atraso atual, o caminho medido e a situação. Verde = ajustado; amarelo = ajustado com algum aviso; vermelho = não deu para medir.

### Canal

![Janela do Canal](docs/tela-canal.png)

- **Atraso:** o atraso atual, em amostras e em ms.
- **Ajuste automático:** ligado (padrão), a medição define o atraso. Desligado, o canal mantém o atraso que você puser à mão, e a medição leva esse valor em conta.
- **Atraso (amostras):** para ajustar à mão: digite o valor na caixa ou use os botões **−1 / +1** para o ajuste fino (uma amostra por clique). No retorno, a latência do efeito tem os mesmos botões.
- **Última medição:** o caminho até a Referência e o caminho mais lento.

### Envios

Para trilhas que só alimentam auxes (no template, o BAIXO-IN). A janela mostra "Mantendo os auxes rodando na medição" e o nome da Referência. Não tem atraso nem ajuste.

### Retorno: fim e Retorno: início

| Retorno: fim | Retorno: início |
|---|---|
| ![](docs/tela-retorno-fim.png) | ![](docs/tela-retorno-inicio.png) |

- **Seco menos molhado:** o resultado da conta explicada em [Entendendo os auxes paralelos](#entendendo-os-auxes-paralelos-início-e-fim). É o atraso que o retorno recebe.
- **Latência dos plugins do efeito** e **Medir sozinho:** veja o passo 4.
- **Par encontrado / Falta o par:** confere se o início e o fim estão no mesmo aux.

## Usando junto com o PFL Solo

Os dois plugins foram feitos para o mesmo template e não atrapalham um ao outro:

- **No mesmo canal:** Compensação Automática no **1º insert**, [PFL Solo](https://github.com/tiadbelemitapevi/pfl-solo) no **último**.
- **Na LIVE:** a Referência vai no 1º insert. O aux de monitor (MON) recebe a LIVE pelo envio, depois de toda a cadeia dela; por isso o fone também fica mudo durante a medição.
- **Antes de medir, desligue os PFL.** Um canal em PFL leva o ruído de teste direto para o fone, porque o PFL pega o sinal antes da LIVE.

## Perguntas frequentes

**Por que não usar a compensação de latência do próprio Logic?**
Com entradas ao vivo, a compensação do Logic não alinha os canais monitorados entre si do jeito que a mixagem ao vivo precisa. Por isso o alinhamento manual com Sample Delay era usado, e este plugin automatiza exatamente esse método.

**Quando preciso medir de novo?**
Sempre que trocar ou acrescentar um plugin com latência, **ligar ou desligar** um plugin no insert, mudar um ajuste que mexe na latência (por exemplo, *lookahead* ou modo de qualidade), mudar o roteamento de buses e grupos ou mudar a taxa de amostragem.

**Um canal ficou "não medido". E agora?**
O ruído de teste não chegou na Referência. Quase sempre é canal **mudo**, **fader em −∞** ou saída que não vai para a Referência. O atraso desse canal fica como estava, e o **alvo guardado** garante que ele continue alinhado com os outros. Se mexeu nos plugins desse canal, abra o fader, tire o mute e meça de novo.

**Um canal ficou "não processado". E agora?**
O Logic não estava processando aquele canal. Numa entrada, ligue a monitoração (**I**). Num aux que funciona como canal (como os de baixo), precisa estar chegando algum sinal nele.

**Um canal com gerador não mede.**
Plugins que **trocam** o som do canal por outro (um Test Oscillator, um Trigger em 100% amostra) não deixam o ruído de teste passar. Deixe esse canal com o atraso que já tem (o alvo guardado mantém o alinhamento) ou ajuste à mão. Cuidado com medir com o plugin em bypass: no Logic, plugin desligado também deixa de atrasar, então a medição sai **sem** a latência dele, e o atraso do canal fica errado por essa latência.

**"Haas: valeu o lado que chega primeiro". O que é?**
O teste desse canal chegou na Referência duas vezes: um lado (L ou R) mais cedo e o outro mais tarde. É o **Haas** (um Sample Delay que atrasa um lado), e o plugin alinha pelo lado que chega primeiro. Está certo, é só informação. No template aparece em VIOLÃO, GUITARRA, CORAL, T e OVERS.

**"DOIS CAMINHOS: falta o par de Retorno num aux paralelo?" O que é?**
O teste chegou duas vezes nos **dois lados**, com tempos diferentes. Isso não é Haas: quase sempre é um envio para um aux paralelo (compressão, saturação) **sem** o par **Retorno: início/fim**. O plugin usa o caminho mais forte e avisa em amarelo. Coloque o par no aux e meça de novo.

**Canal com gate ou expansor não mede.**
O ruído de teste toca baixinho e, se o canal tem um filtro forte antes do gate (por exemplo, só graves), o gate pode não abrir e o teste não passa. No template é o caso do **BAIXO-LO** (o expansor, botão GATE, do bx_console fecha), do **BAIXO-HI** (Gate no fim da cadeia: às vezes abre, às vezes não) e dos canais com **Trigger** (BUMBO e CAIXA-TOP).

**Deixe como está.** O alvo guardado mantém esses canais com o atraso certo que já têm. **Não** meça com o gate ou o Trigger em bypass, nem com o instrumento tocando:
- No **BAIXO-LO**, com o gate aberto ele é medido, mas o filtro forte de graves faz o som chegar uns 3 ms depois da latência real. Ele mediu 2631 em vez de 2477 e subiu o alvo de todos os canais (veja a pergunta sobre o alvo guardado).
- No **Trigger**, desligar o plugin tira a latência dele da medição, e o atraso do canal fica errado por essa latência.

Se trocar plugins num desses canais, ajuste o atraso à mão (**Ajuste automático desligado**), somando as latências.

**No template, por que tantos canais aparecem como "não medido"?**
São os canais que ficam com o **fader em −∞** ou **mudos** quando não estão em uso (por exemplo AMARELO, AZUL, BRANCO, AVULSO, PC AUDIO, PC VIDEO, VMIX CALL, CHIMBAL, CAIXA-BOT, OBOÉ, CAMPANARE, FAGOTE, CAIXA-ARO, CREIO), mais os de gate/Trigger acima. É normal: eles ficam com o atraso de antes e o alvo guardado continua o mesmo, então quando o fader abrir eles já estão alinhados. Se mudar os plugins de um deles, abra o fader, tire o mute e meça de novo.

**A medição dá um pouco diferente da soma das latências que o Logic mostra ao passar o mouse.**
Exemplo: nas vozes com o Waves Tune desligado, a soma dá 420 e a medição dá 424–425. A soma é a latência que os plugins **declaram**. A medição é quando o som **chega de verdade**, e inclui o pequeno deslocamento que filtros e EQs causam na onda (passa-altas, de-esser, crossover de compressor multibanda). Não é um plugin errado: são pedacinhos de vários filtros. 5 amostras são 0,1 ms, uns 3,5 cm de distância de microfone, e não se ouve. Isso só pesa quando o mesmo som entra por dois canais em nível parecido (dois microfones no mesmo cantor, por exemplo).

**Um canal deu bem mais que a soma das latências.**
Algum plugin atrasa o som **sem declarar a latência ao Logic**. Por isso o Logic não mostra nada ao passar o mouse, e nem a compensação do próprio Logic corrigiria. No template é o **Waves Tune**: as vozes com ele ligado (VERMELHO, AMARELO, BACKs) medem 457, e com ele desligado (AZUL, BRANCO) medem 424–425. São ~33 amostras que ele não informa. A medição pega esse atraso, e é para isso que ela serve.

**Desligar um plugin no insert muda o alinhamento?**
Sim. No Logic, plugin desligado deixa de atrasar o som, e o canal passa a chegar antes do que foi medido. Ligar e desligar o Waves Tune durante o culto, por exemplo, muda aquela voz em 33 amostras. O melhor é deixar o plugin **sempre ligado** e, quando não quiser o efeito, neutralizar dentro do próprio plugin. Se mudar o que fica ligado ou desligado, meça de novo.

**O alvo guardado subiu (por exemplo, para 2631) e todos os canais ganharam atraso.**
Um canal com caminho maior que o alvo foi medido, e o alvo subiu para ele. No template isso aconteceu quando o BAIXO-LO foi medido com o gate aberto: o filtro de graves somou uns 3 ms. Para voltar: na janela da Referência, digite **2477** em **Alvo guardado**, deixe o gate do BAIXO-LO ligado e meça de novo.

**Por que a lista não mostra todas as Compensações que o Logic tem carregadas?**
O Logic às vezes cria instâncias do plugin fora das trilhas: depois de trocar ou remover um plugin (para poder desfazer) ou por conta própria ao abrir o projeto. Elas não têm nome de trilha e não processam áudio. Desde a 1.0.5 o plugin ignora essas instâncias; antes elas apareciam como "Canal 42", "Canal 43" e seguravam o alvo guardado.

**Mede ao vivo ou na reprodução?**
Os dois funcionam. O normal é medir **ao vivo**, que é como o template é usado: com a monitoração (**I**) ligada ou com a trilha armada para gravação (**R**). Com o **R**, meça com o **transporte parado**; tocando, a trilha armada pode deixar de ouvir a entrada e passar a tocar o que está gravado nela.

**Aumenta a latência total?**
Não além do necessário: tudo é alinhado ao caminho mais lento, igual ao alinhamento manual.

**Qual o atraso máximo?**
32.768 amostras (683 ms a 48 kHz).

**Gasta processamento?**
Muito pouco: no dia a dia é só uma linha de atraso. A conta da medição roda fora do áudio.

**Como desinstalar?**
Feche o Logic e apague `/Library/Audio/Plug-Ins/Components/Compensacao Automatica.component`.

## Testado

### No Logic Pro (dezembro de 2026, Mac com Apple Silicon, buffer de 1024, ao vivo)

Projeto de teste com três canais de entrada, um bus no meio do caminho, um retorno de reverb e a Referência num aux que soma tudo. As latências foram simuladas com o **Sample Delay** do próprio Logic, para saber o valor certo de antemão. Todas as entradas estavam em silêncio digital, então o Logic só voltou a processar os auxes por causa do chiado de −96 dBFS da medição.

| Caminho | Medido | Atraso aplicado |
|---|---|---|
| Canal com 1300 amostras | 1300 | 0 (o mais lento) |
| Canal com 500 + bus com 200 | 700 | 600 |
| Canal sem atraso | 0 | 1300 |
| Retorno com ChromaVerb (8 ms de pre-delay) | seco 200 a mais que o molhado | 200 |

Todos exatos na amostra, com sincronia "exata, ao vivo". O pre-delay do reverb ficou intacto, como deve. O **Desfazer** voltou os atrasos anteriores, e os atrasos ficaram salvos no projeto (fechando e abrindo o Logic).

![Resultado no Logic](docs/logic-resultado.jpg)

### No template da igreja (TEMPLATE-KENETH-V14, versão 1.0.4)

Medição ao vivo com a monitoração ligada e as entradas em silêncio: os canais com Haas (VIOLÃO, GUITARRA, CORAL, T, OVERS) alinhados pelo lado que chega primeiro, BAIXO-HI e BAIXO-STR medidos com o BAIXO-IN em **Envios**, TECLADO-2 em 2357 e todos os retornos em 0 (EF-BANDA e EF-B-PLATE em 64). Os canais com fader em −∞, mudos ou com gate/Trigger ficaram com o atraso de antes, com o alvo guardado em 2477. As vozes mostraram o atraso que o Waves Tune não declara: 457 com ele ligado, 424–425 com ele desligado.

### Simulação e plugin completo

- **Simulação do Logic:** uma cópia simplificada do template (entradas, auxes de baixo, buses de caixa e bateria, grupos, compressão paralela, doubler, reverbs com pre-delay, canal com fader em −∞ e canal mudo), em várias situações: ao vivo, ao vivo com o transporte parado, reprodução em rajadas, madrugada (tudo em silêncio, com o Logic parando os auxes) e silêncio digital absoluto. Os atrasos calculados batem com o alinhamento manual feito antes no template: por exemplo CAIXA-TOP 1126, CAIXA-ARO 2175, TOM 2368, EF-BAT 193, EF-B-PLATE 64 e os paralelos em 0.
- **Plugin completo, em tempo real:** canais com latências diferentes, um bus, um retorno de reverb e a Referência. Atrasos aplicados nos parâmetros, impulso saindo exatamente no atraso certo, resultado salvo no projeto e desfazer.

## Limitações conhecidas

- A medição corta o som por alguns segundos: faça antes da transmissão.
- Canais mudos ou com fader em −∞ não são medidos.
- Plugins que trocam o som por outro (por exemplo, um Trigger em 100% amostra) podem impedir a medição daquele canal; nesse caso ajuste à mão.
- Gates e expansores depois de um filtro forte podem não abrir com o ruído de teste (veja as perguntas frequentes).
- Canais com filtro muito forte (só graves, como o BAIXO-LO) medem o atraso do filtro junto com a latência, uns milissegundos a mais. Nesses, use o valor guardado em vez de medir com o gate aberto.
- Desligar um plugin no insert muda a latência do canal. Depois de medir, mantenha ligados os plugins que estavam ligados.
- Plugins que distorcem ou comprimem muito (overdrive, gate abrindo e fechando) deixam a medição daquele canal menos precisa: pode variar 1 a 2 ms de uma medição para outra.
- A latência dos próprios reverbs e delays nos retornos não é medida (veja o passo 4).
- Funciona dentro de um mesmo projeto do Logic aberto. O instalador não é assinado pela Apple, por isso o macOS pode pedir a liberação descrita na instalação.

---

## Para quem for mexer no código

- **`Source/AlCore.h`:** o núcleo, sem JUCE. Registro compartilhado entre as instâncias, linha de atraso, injeção do ruído de teste, gravação, sincronia (ciclos ao vivo ou relógio do Logic), correlação por FFT e o cálculo dos atrasos de canais e retornos.
- **`Source/PluginProcessor.*` e `Source/PluginEditor.*`:** o plugin e as janelas, em JUCE 8.
- **`ci/patch_juce.py`:** um pequeno patch no wrapper AU do JUCE que passa para o plugin o carimbo de tempo de cada bloco (o relógio de amostras do Logic).
- **`tests/test_core.cpp`:** um "Logic de mentira" com a topologia do template, ao vivo, sem relógio e em reprodução.
- **`tests/test_plugin.cpp`:** o plugin inteiro em tempo real, com prints das janelas.
- **`.github/workflows/build-mac.yml`:** compila em um Mac do GitHub (Universal), valida com `auval -strict`, gera o `.pkg` e o instala para validar de novo. Publica a Release quando o commit pede (`[release]`) ou com uma tag `v*`.
- **`build_mac.sh`:** compila no próprio Mac. Precisa das Command Line Tools e do CMake.

Veja também: [PFL Solo](https://github.com/tiadbelemitapevi/pfl-solo), o PFL da mesa de som no Logic.

Feito com [JUCE](https://juce.com).
