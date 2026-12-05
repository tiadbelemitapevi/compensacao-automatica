## Compensação Automática para Logic Pro

Baixe o **Compensacao-Automatica-x.y.z.pkg** abaixo e abra para instalar (feche o Logic antes).

Se o macOS disser que não pode abrir porque o desenvolvedor não foi identificado:
**Ajustes do Sistema › Privacidade e Segurança**, role até o aviso e clique em **Abrir Mesmo Assim**.

Como montar e usar, passo a passo: [página do projeto](https://github.com/tiadbelemitapevi/compensacao-automatica#readme).

### Novidades da 1.0.5
- Instâncias do plugin que o Logic cria por conta própria, fora das trilhas (apareciam na lista como "Canal 42", "Canal 43"...), agora são ignoradas: não aparecem na lista, não entram na medição e não seguram mais o alvo guardado.

### Novidades da 1.0.4
- **Função Envios:** para trilhas que só alimentam auxes (no template, o BAIXO-IN). Mantém os auxes rodando na medição sem entrar na conta nem na lista. Substitui o truque do "Canal com ajuste desligado e atraso 0".
- **Haas x aux paralelo sem par:** a Referência agora escuta L e R separados. Haas (um lado atrasado) alinha pelo lado que chega primeiro, em verde. Dois caminhos nos dois lados (aux paralelo sem o par de Retorno) usa o mais forte e avisa em amarelo.
- **Retornos:** quem manda para um reverb/delay com Haas agora conta pelo lado que chega primeiro. Na 1.0.3 isso podia dar um "secos diferentes" de mais de 1000 amostras.
- **Canal manual que não mede** (Ajuste automático desligado) também segura o alvo guardado.

### Novidades da 1.0.3
- Canal que chega por **dois caminhos** (Haas, dobra de estéreo) agora usa o que chega **primeiro** (o seco). Na 1.0.2 podia pegar o atrasado e desalinhar canais como VIOLÃO, GUITARRA e CORAL.
- Canais muito filtrados (só graves) são medidos pela resposta do caminho.

### Novidades da 1.0.2
- **Alvo guardado:** se algum canal não puder ser medido (mudo, fader em −∞), os outros continuam alinhados com ele; a janela da Referência avisa quantos canais ficaram sem medir.
- **Botões −1 / +1** no atraso (e na latência do efeito, no retorno) para ajuste fino de uma amostra.
