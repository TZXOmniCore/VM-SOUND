# VM SOUND — auditoria de branches para a beta 0.1.0

Data da auditoria: 14/12/2026
Branch de release: `beta/0.1.0`
Base: `main` no commit `7221d05796f5d51a8e99b7bfe32d5d85875bc8cd`

## Regra de integração

Os branches de feature foram comparados com `main`. A maior parte das linhas antigas diverge da ancestralidade atual por merges/squashes e contém centenas de commits na contagem de comparação. Isso não significa que todo esse conteúdo esteja ausente. Não fazer merge integral dessas linhas sobre a main: há risco real de regressão e de substituir implementações posteriores.

## Resultado por branch

| Branch | Resultado |
|---|---|
| `feature/mixer-core` | Entrega integrada pela PR #6 (merge em 11/12/2026). O motor atual contém mixer estéreo com ganho, pan, mute, solo e medidores. Não reaplicar o branch antigo. |
| `feature/mixer-core-main` | Ancestralidade anterior; sem mudanças líquidas a transportar que justifiquem merge sobre a main. |
| `feature/audio-graph-core` | Trabalho de graph integrado e evoluído pela PR #7. O branch está atrás da main. |
| `feature/clip-playback` | PR #3 foi encerrada sem merge porque a implementação foi substituída. Reprodução por clipe, timeline, conversão e testes existem na main em versões posteriores. Não importar a implementação antiga. |
| `feature/clip-playback-quality` | Conteúdo comparado: seu playback tem 301 linhas e 206 linhas de testes; main tem 619 linhas e 735 linhas de testes. Main acrescenta FIR sinc polifásico (1024 fases, 64–2048 taps), validação de amostras finitas, limites de trim/region, saturação Float32 e testes adicionais. Branch é anterior; não há patch exclusivo útil a transportar. |
| `feature/clip-playback-refactor` | Conteúdo comparado: reproduz a implementação antiga do playback (~301 linhas), enquanto main tem 619 linhas e testes mais completos. A main contém garantias ausentes no branch; não transportar código antigo. |
| `feature/wasapi-failure-classification` | O branch tem backend WASAPI de 743 linhas; main tem 2.108 linhas, com classificação em `detail/wasapi_failure_classification.hpp`, monitoramento de mudança de dispositivo, publicação única de falhas e tratamento de render/capture. Branch é ancestral; não substitui o backend atual. |
| `feature/wav-decoder` | Ancestralidade anterior; decodificadores WAV/AIFF e conversão PCM já estão na main. |
| `ci/foundation-validation` | Diferença líquida identificada: documentação de validação. Não contém uma implementação de produto que justifique merge. |

## Conteúdo confirmado na main antes da beta

- Mixer estéreo, graph de até 32 faixas e processamento por faixa.
- Reprodução de clipes e regiões de timeline.
- WAV/AIFF, decoder de áudio e conversão PCM.
- EQ paramétrico de 8 bandas e compressor por faixa.
- Gravação WASAPI, monitoramento e métricas de entrada.
- Cache/análise de waveform e exportação WAV offline.
- Persistência versionada de projetos (schema 6).

## Estado da integração nativa da beta 0.1.0

A branch `beta/0.1.0` já contém um host Win32 com WebView2 e uma ponte de mensagens para o `AudioApplication` em C++. A UI não usa Web Audio como motor de produção quando executada dentro do `vmsound.exe`.

Comandos já ligados ao host nativo:
- Criar, abrir e salvar projetos usando o formato versionado do motor.
- Importar áudio pelo seletor nativo do Windows e inserir a região na faixa selecionada, na posição do cursor.
- Play, pause, stop e seek no transporte C++/WASAPI.
- Gravação WASAPI com inserção do take no projeto.
- Exportação WAV pelo `WavProjectExporter` em PCM16, PCM24, PCM32 ou Float32.
- Sincronização do modelo de faixas, regiões, fades, BPM, mixer, EQ paramétrico e compressor por faixa.

Limitações atuais que não podem ser apresentadas como concluídas:
- A forma de onda calculada pelo serviço nativo ainda não é desenhada na timeline do WebView2; a beta informa explicitamente essa indisponibilidade.
- Não há ainda medição de progresso/cancelamento da exportação no painel, nem suporte a arrastar arquivos do Explorer para importar.
- Voice Lab, transformação avançada de voz, separação por IA, áudio espacial/surround e masterização avançada permanecem fora desta beta.
- A beta requer o Microsoft Edge WebView2 Evergreen Runtime instalado no Windows.
- Não houve validação em dispositivos físicos WASAPI/ASIO nem aprovação final do pacote até a conclusão integral do CI.

A execução de CI precisa passar no MSVC x64, nos testes Catch2, nos smoke tools WASAPI/WAV e na geração do artefato Windows antes de a beta ser anunciada como validada.

## Decisão

A beta nasce numa branch separada, `beta/0.1.0`, baseada na main corrigida. Integrações de UI e empacotamento são feitas ali; não se faz merge cego das branches históricas e não se altera a main até a beta demonstrar build/teste e operação de hardware.


## Verificação de conteúdo dos branches (14/12/2026)

- `feature/clip-playback-quality` e `feature/clip-playback-refactor` carregam uma versão antiga do playback; a main tem implementação mais completa e uma suíte de regressão muito maior. Não há patch exclusivo identificado que justifique substituir a main.
- `feature/wasapi-failure-classification` contém um backend WASAPI anterior, sem o conjunto atual de monitoramento de mudança de dispositivo e publicação de falhas. A main já contém a versão evoluída.
- `feature/mixer-core` inclui uma suíte de mixer menor (97 linhas, 5 casos); a main tem a suíte evoluída (227 linhas, 13 casos) e o mixer integrado ao grafo.
- `ci/foundation-validation` adiciona documentação, mas a main tem `docs/BUILD_VALIDATION.md` mais atual e completa; essa versão atual foi copiada para a branch beta.

Decisão final: os branches nomeados foram auditados por conteúdo. Nenhuma alteração funcional exclusiva, comprovada e ainda ausente que deva substituir a main foi identificada. Não houve merge integral de linhas históricas divergentes para evitar regressões.
