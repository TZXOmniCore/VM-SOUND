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
| `feature/clip-playback-quality` | Linha divergente. A contagem de commits à frente não é prova de código ausente. Não mesclar em bloco; comparar arquivos específicos contra os equivalentes atuais. |
| `feature/clip-playback-refactor` | Linha divergente. Não mesclar em bloco; preservar as implementações atuais e transportar apenas correções comprovadamente ausentes. |
| `feature/wasapi-failure-classification` | Classificação de falhas WASAPI já existe na main e foi corrigida na sequência de commits da main. O branch antigo não deve substituir o backend atual. |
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

## Lacunas para a beta utilizável

- A pasta `ui/` é uma prévia HTML/CSS/JS e ainda usa Web Audio para playback e export; não fala com o motor C++.
- A solução precisa de um host Windows nativo e uma ponte de comandos com o motor C++.
- O CI da base compilava em Windows/Linux, mas os testes Catch2 ainda apresentavam falhas. A beta não deve ser anunciada como validada até a nova execução passar.

## Decisão

A beta nasce numa branch separada, `beta/0.1.0`, baseada na main corrigida. Integrações de UI e empacotamento são feitas ali; não se faz merge cego das branches históricas e não se altera a main até a beta demonstrar build/teste e operação de hardware.
