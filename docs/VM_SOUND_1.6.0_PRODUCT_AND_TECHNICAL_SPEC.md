# VM SOUND 1.6.0 — Editor de música completo, acessível e com DSP real

## Decisão de produto (requisito obrigatório)
VM SOUND é um **editor/modificador de músicas**, não um player e não um DAW voltado principalmente à composição do zero. O fluxo principal é importar uma música existente, editar suas partes, modificar timbre/dinâmica/espacialidade, ouvir o resultado processado, salvar o projeto e exportar a música modificada.

A versão Iniciante e a versão Expert precisam oferecer **o mesmo conjunto de ferramentas e a mesma capacidade de processamento**. A diferença é exclusivamente a apresentação e a forma de controlar:
- **Iniciante:** interface direta, visual, compacta, com nomes curtos, ícones reconhecíveis, controles grandes e presets de partida. Não despejar explicações técnicas nem esconder ferramentas.
- **Expert:** controles técnicos completos, parâmetros numéricos, curvas, roteamento, medidores e edição detalhada.
- Trocar de modo não pode remover, resetar, converter destrutivamente ou tornar inacessível qualquer ajuste. Ambos editam os mesmos parâmetros, no mesmo projeto e na mesma cadeia DSP.
- O modo Iniciante não é uma versão capada. Nenhum efeito ou ferramenta de edição pode existir apenas no Expert. A mesma ação pode ter um controle simplificado no Iniciante e um controle detalhado no Expert.

## Diagnóstico confirmado na main (2026-12-19)
- `ui/js/30-preview-audio.js` implementa prévia no navegador; seu comentário e código declaram que o compressor não é aplicado.
- `ui/js/60-views.js` informa que EQ e compressor não afetam o som na prévia / compressor só armazena valores.
- `ui/js/62-view-fx.js` mantém parâmetros EQ/compressor no documento de projeto e chama `applyAudio()`, mas isso não prova que a cadeia nativa WASAPI use esses parâmetros.
- `src/audio/audio_graph_processor.cpp` contém processamento de EQ e compressor por faixa no grafo nativo.
- `src/platform/windows/vmsound_desktop_host.cpp` recebe atualmente mensagens WebView2 apenas para arrastar a janela; não encaminha comandos DSP.
- O `CMakeLists.txt` compila `vmsound_desktop` somente com `src/platform/windows/vmsound_desktop_host.cpp`. Embora o alvo faça link com `VMSound::Core`, o host inspecionado não instancia `AudioApplication`, não cria backend WASAPI e não carrega projeto no motor. Portanto, o executável de desktop atualmente hospeda a UI, mas não conecta o transporte/edição dessa UI ao motor C++.
- A prévia Web Audio é quem reproduz o áudio na página de prévia. Isso explica a discrepância relatada: ouvir o arquivo não comprova que o motor C++ está tocando ou recebendo os ajustes. A integração nativa do host é um bloqueador P0, anterior à adição de novos efeitos.

## Experiência principal de edição
O primeiro fluxo visível após abrir/importar uma música deve ser o **Editor**, não uma tela com aparência de player.
- Abrir/importar áudio e mostrar forma de onda real na linha do tempo.
- Editar música existente: selecionar trecho, cortar, dividir, aparar início/fim, mover, duplicar/copiar/colar, excluir, aplicar fades e ajustar volume por trecho.
- Operações não destrutivas sempre que possível, com desfazer/refazer e confirmação para ações destrutivas.
- Múltiplas faixas para organizar original, voz, instrumental/stems e versões processadas.
- Seleção clara de faixa/trecho alvo: deixar explícito se o efeito será aplicado ao trecho, faixa ou master.
- Transporte (play/pause/stop/seek) é monitoramento da edição, não o propósito do produto.
- Salvar projeto, reabrir sem perder mídia/parâmetros e exportar áudio renderizado com todos os efeitos ativos.

## Paridade de ferramentas entre Iniciante e Expert
A matriz abaixo é escopo de produto; não afirmar implementado até o motor e os testes comprovarem.

| Família | Ferramentas que precisam existir nos dois modos | Iniciante | Expert |
|---|---|---|---|
| Edição de áudio | selecionar, cortar, dividir, aparar, mover, duplicar, fades, ganho por trecho, desfazer/refazer | ações diretas com ícones e alças visuais | edição precisa, valores e atalhos |
| EQ | grave, médios, agudos e EQ paramétrico multibanda | controles Grave/Médio/Agudo + presets; abrir bandas detalhadas sem trocar modo | EQ paramétrico completo, frequência, ganho, Q, tipos de filtro e curva |
| Dinâmica | compressor, limiter, gate/expander e de-esser | intensidade/voz mais controlada, presets e sliders simples | threshold, ratio, attack, release, knee, makeup, lookahead quando suportado |
| Espaço/ambiente | reverb, delay/eco, chorus, flanger, phaser, width/pan | controles de quantidade, tempo/tipo em seletores simples | parâmetros completos, sincronização, feedback, filtros e roteamento |
| Timbre | saturação, distorção, filtros e tonalidade | controles de intensidade e presets | drive, curvas, filtros e parâmetros avançados |
| Voz | limpar ruído, clareza, presença, pitch/formantes e estilos de voz quando implementados | ações simples e presets de resultado | parâmetros detalhados e cadeia editável |
| Separação | voz, instrumental e stems adicionais | ações guiadas e resultado organizado em faixas | configurações e controle avançado do processo |
| Master | loudness, pico/true peak, limiter, balanço tonal e exportação | metas/presets compreensíveis e indicador de resultado | LUFS, RMS, true peak, oversampling e limites técnicos |
| Espaço estéreo | pan, largura, mono compatibility e espacialização | controles visuais e presets | parâmetros e medição técnica |
| Automação | automatizar parâmetros suportados ao longo do tempo | pontos/curvas visuais simples | envelopes precisos, curvas e edição numérica |
| Projeto/saída | salvar, versões, exportar e comparar A/B | botões claros e poucas etapas | formatos, sample rate, bit depth, dither e opções detalhadas |

## Regras de interface
- Modo Iniciante deve ser o padrão em uma instalação nova; escolha persistida por usuário.
- Alternância Iniciante/Expert sempre visível no editor, sem modal de confirmação.
- Não colocar um modo atrás de configurações obscuras.
- Ícones consistentes e rótulos em português. Não usar apenas ícone sem rótulo para funções não óbvias.
- Em Iniciante, mostrar controles de uso frequente primeiro; ferramentas avançadas permanecem acessíveis em seções recolhíveis ou painéis compactos, sem serem removidas.
- Um controle simplificado precisa mapear para parâmetros DSP reais e refletir o estado técnico correspondente no Expert.
- Presets são ponto de partida não destrutivo. Não podem mascarar valores nem sobrescrever parâmetros inesperadamente.
- Toda ação deve ter feedback de estado: aplicado, bypass, processando, indisponível ou erro.
- A/B original/processado deve alternar sem apagar ajustes.
- Controles precisam ser utilizáveis com mouse/teclado e exibir valor atual, faixa e reset.
- Não criar botões decorativos nem opções que aparentem funcionar quando o processador ainda não existe. Se um recurso ainda não estiver implementado, não apresentá-lo como ativo.

## Motor de áudio e integração obrigatória
- UI envia comandos tipados e validados ao host nativo; host encaminha para AudioApplication/AudioRuntimeService e para o grafo ativo.
- UI recebe confirmação do estado efetivamente aplicado e erros do motor. Não assumir sucesso só porque o input mudou.
- Separar thread de controle e callback de áudio: nenhuma alocação, mutex bloqueante, I/O, parsing JSON ou chamada WebView2 no callback.
- Publicar parâmetros por mecanismo seguro para o callback (atômicos ou estado imutável preparado), preservando transições suaves e evitando data races.
- Playback, monitoramento e exportação precisam compartilhar a mesma definição de cadeia DSP. Se exportação offline usar outro caminho, provar equivalência por testes.
- Cada efeito deve ter processor DSP real, bypass, parâmetros validados, estado de prepare/release, testes de sinal e serialização do projeto.
- Efeitos devem ter ordem explícita na cadeia e poder ser ativados/desativados sem perder parâmetros.
- Nunca simular reverb/limiter/de-esser/etc. com alteração cosmética ou apenas curva desenhada. Não mostrar um efeito como funcional enquanto não houver DSP real integrado.

## Validação de processamento
- EQ: sinais senoidais/multitom e análise espectral demonstram boost/cut na banda correta, com bandas distantes dentro da tolerância.
- Compressor: sinal acima do threshold demonstra redução de ganho esperada; bypass recupera sinal original.
- Reverb/delay/modulação: impulsos e sinais de teste validam cauda, tempo, feedback, estabilidade e ausência de clipping/NaN.
- Integração: alterar controle na UI → receber confirmação do host → processar callback → medir saída diferente.
- A/B: alternar dry/wet sem resetar parâmetros.
- Exportação: arquivo exportado contém os mesmos efeitos ativos e parâmetros da reprodução.
- Regressão: mono/estéreo, sample rates suportados, seek/stop/restart, mudança durante reprodução, projeto salvo/reaberto e cancelamento de exportação.
- Windows MSVC x64 build + CTest integral + smoke test com WASAPI real são gates separados. Não declarar validação física se só houve CI.

## Critérios de aceite
- [ ] Editor é o fluxo principal e não parece um player.
- [ ] Iniciante e Expert têm paridade de ferramentas e efeitos.
- [ ] Alternância persiste e mantém parâmetros e projeto.
- [ ] Edição de trechos funciona de verdade (cortar/dividir/aparar/mover/fades/undo/redo).
- [ ] Grave, médios, agudos e EQ paramétrico alteram o sinal real.
- [ ] Compressor/limiter/gate/de-esser só aparecem ativos quando DSP real estiver integrado.
- [ ] Reverb/delay/chorus/flanger/phaser/saturação têm DSP real, bypass e testes antes de serem marcados prontos.
- [ ] Voz, separação, espacial e masterização não são anunciadas como funcionais sem implementação real.
- [ ] UI confirma estado aplicado, bypass e erros do motor.
- [ ] Reprodução e exportação aplicam a mesma cadeia.
- [ ] A/B original/processado funciona.
- [ ] Nenhum botão decorativo ou controle sem ação.
- [ ] Build, testes automatizados e smoke test Windows documentados.

## Ordem de execução
1. Mapear importação, transporte, comandos WebView2, AudioApplication, AudioRuntimeService, grafo e exportação.
2. Integrar a ponte nativa de parâmetros DSP com mensagens tipadas, confirmação e snapshots seguros.
3. Corrigir e provar EQ/compressor existentes com testes unitários e de integração.
4. Construir a arquitetura de cadeia de efeitos extensível; implementar os efeitos adicionais em módulos DSP testados.
5. Completar ferramentas reais de edição de trechos e fluxo de projeto.
6. Implementar a camada Iniciante com paridade total, sincronizada com Expert.
7. Validar exportação, build Windows e comportamento com WASAPI.
8. Atualizar documentação e changelog com evidências reais.

## Restrições
- Trabalhar em `development/1.6.0`; não alterar main nesta etapa.
- Preservar o design original da UI como base; evoluir componentes existentes, sem substituir por mockup genérico.
- Não remover funcionalidades avançadas.
- Não chamar de concluído sem evidência por critério de aceite.
- Não marcar recurso como implementado só porque aparece na interface ou salva parâmetros.
