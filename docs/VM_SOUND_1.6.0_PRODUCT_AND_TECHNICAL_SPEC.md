# VM SOUND 1.6.0 — Editor acessível e processamento real

## Objetivo
A versão 1.6 transforma o fluxo principal em um modificador/editor de áudio. Não é uma reformulação cosmética nem um player com controles decorativos. O modo Iniciante e o modo Expert compartilham o mesmo projeto, estado e motor DSP.

## Diagnóstico confirmado na main (2026-12-19)
- `ui/js/30-preview-audio.js` implementa prévia no navegador; seu comentário e código declaram que o compressor não é aplicado.
- `ui/js/60-views.js` informa que EQ e compressor não afetam o som na prévia / compressor só armazena valores.
- `ui/js/62-view-fx.js` mantém parâmetros EQ/compressor no documento de projeto e chama `applyAudio()`, mas isso não prova que a cadeia nativa WASAPI use esses parâmetros.
- `src/audio/audio_graph_processor.cpp` processa EQ e compressor por faixa no grafo nativo.
- `src/platform/windows/vmsound_desktop_host.cpp` recebe atualmente mensagens WebView2 para arrastar a janela; não foi encontrada nessa inspeção uma ponte de comandos DSP para UI.
- Portanto, não confundir a prévia web com o áudio do executável. O caminho de execução e exportação precisa ser verificado e integrado.

## Requisitos de produto

### Modos de trabalho
1. **Iniciante** (modo padrão em instalação nova): ações claras e diretas, linguagem comum, ícones consistentes, ajuda curta e valores em unidades compreensíveis.
2. **Expert**: mantém acesso aos parâmetros técnicos e telas avançadas existentes (EQ paramétrico, compressor, mixer, roteamento, medição).
3. Alternância visível e persistente. Ambos editam os mesmos parâmetros; alternar modo nunca duplica projeto, estado ou cadeia de áudio.

### Fluxo Iniciante
- Importar áudio e abrir diretamente o espaço de edição.
- Painel principal com cartões/controles claros: Grave, Médios, Agudos, Volume, Voz, Efeitos, Espaço estéreo e Masterização.
- Grave/Médios/Agudos devem mapear para bandas/filtros DSP definidos e documentados, não para ganho geral disfarçado.
- Cada controle oferece faixa visual, valor atual, explicação simples, reset individual e bypass/antes-depois.
- Presets são ponto de partida não destrutivo; mostrar quais parâmetros foram alterados.
- Prévia processada durante reprodução, com latência/estado visível; A/B alterna entre sinal original e processado sem perder ajustes.
- Salvar projeto e exportar áudio processado. Nunca exportar silenciosamente o sinal seco se o usuário ativou efeitos.

### Fluxo Expert
- Manter EQ paramétrico de 8 bandas, compressor estéreo, mixer, ganho/pan/mute/solo, medidores e parâmetros detalhados.
- Parâmetros avançados devem continuar editáveis e sincronizados com os controles equivalentes do modo Iniciante.
- Não remover recursos existentes para simplificar a tela padrão.

## Arquitetura obrigatória
- UI envia comandos tipados/validados ao host nativo; host encaminha para AudioApplication/AudioRuntimeService e para o grafo ativo.
- UI recebe confirmação/estado efetivo e erros. Não assumir sucesso só porque o input mudou.
- Separar thread de controle e callback de áudio: nenhuma alocação, mutex bloqueante, I/O, parsing JSON ou chamada WebView2 no callback.
- Publicar snapshots de parâmetros com mecanismo seguro para o callback (atômicos/estado imutável preparado), preservando transições suaves e evitando data races.
- Playback, monitoramento e exportação devem compartilhar a mesma definição de cadeia DSP. Se exportação offline usar outro caminho, provar equivalência por testes.
- Não permitir que a prévia de navegador seja apresentada como resultado do motor nativo no executável.

## Validação de processamento
- Teste de EQ: sinal senoidal/multitom e análise espectral demonstram que boost/cut altera a banda correta e deixa bandas distantes dentro da tolerância.
- Teste de compressor: sinal com amplitude acima do threshold demonstra redução de ganho esperada; bypass deve recuperar sinal original.
- Teste de integração: mudar controle na UI → receber confirmação do host → processar callback → observar medidor/saída diferente.
- Teste A/B: alternar dry/wet sem resetar parâmetros.
- Teste de exportação: exportar arquivo e comparar amostras/métricas com processamento de referência.
- Testes de regressão para mono/estéreo, diferentes sample rates, seek/stop/restart, alteração durante reprodução e ausência de clipping/NaN.
- Windows MSVC x64 build + CTest integral + smoke test com WASAPI real são gates separados. Não declarar validação física se só houve CI.

## Critérios de aceite
- [ ] Modo Iniciante é o modo inicial e usa linguagem clara.
- [ ] Modo Expert preserva controles avançados.
- [ ] Alternância de modo persiste e não altera o som por si só.
- [ ] Grave, médios, agudos e volume alteram audivelmente e mensuravelmente o áudio.
- [ ] Compressor realmente processa o sinal.
- [ ] A interface confirma estado ativo/bypass e erros do motor.
- [ ] Playback e exportação aplicam a mesma cadeia de efeitos.
- [ ] A/B original/processado funciona.
- [ ] Nenhum botão decorativo ou controle sem ação.
- [ ] Build, testes automatizados e smoke test Windows documentados.

## Ordem de execução
1. Mapear o fluxo real de importação, transporte, comandos WebView2, AudioApplication, AudioRuntimeService, grafo e exportação.
2. Fechar a ponte nativa de parâmetros DSP com mensagens tipadas, validação, confirmação e snapshots seguros.
3. Fazer testes DSP unitários e de integração antes de afirmar que o som está modificado.
4. Implementar o modo Iniciante como camada de apresentação sobre os mesmos parâmetros.
5. Manter Expert e validar sincronização bidirecional.
6. Validar exportação, build Windows e comportamento em máquina com WASAPI.
7. Atualizar documentação e changelog com evidências reais.

## Restrições
- Não alterar main nesta etapa; trabalhar em `development/1.6.0`.
- Não substituir o design original da UI por mockup ou página genérica.
- Não remover funcionalidades avançadas.
- Não afirmar que o trabalho está concluído sem evidências dos critérios de aceite.
- Não marcar como resolvido qualquer problema de áudio apenas por build verde.
