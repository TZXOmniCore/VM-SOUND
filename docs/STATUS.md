# VM SOUND — status atual

Last updated: 2026-12-11

## Integração na main

- **PR #6 — Stereo Mixer Core:** integrada em 2026-12-11. O código do mixer está na `main`.
- **PR #7 — Audio Graph / Playback / Timeline / Projects / Waveform:** integrada em 2026-12-11 por merge de dois pais, com resolução das divergências entre a branch e a `main`. A integração inclui as implementações de graph, clip playback, timeline regions, WAV/AIFF import, project schema 4, waveform analysis/cache/viewport/geometry e testes correspondentes.
- **PR #3 — Clip Playback:** a parte de playback está supersedida pelo código mais recente da PR #7. Melhorias exclusivas de WASAPI, classificação de falhas e hardening de caminhos/persistência ainda precisam ser avaliadas e integradas seletivamente. A PR não deve ser considerada totalmente substituída até essa triagem.

## Estado funcional do código integrado

| Área | Estado | Limite conhecido |
|---|---|---|
| Projeto e persistência | Em desenvolvimento | APIs e migrações integradas; falta fluxo GUI completo validado |
| Importação WAV | Em desenvolvimento | Mono/estéreo e codecs suportados pelo decoder |
| Importação AIFF | Em desenvolvimento | AIFF PCM não comprimido |
| Playback e transporte | Em desenvolvimento | Implementação integrada; falta validação Windows ponta a ponta |
| Graph e mixer estéreo | Em desenvolvimento | Até 32 tracks no runtime; buses/roteamento avançado ausentes |
| Timeline e regiões | Em desenvolvimento | Até 64 regiões por track; edição estruturada exige aplicação parada |
| Ganho e fades de região | Em desenvolvimento | Ganho e fades lineares; não há automação avançada |
| Waveform | Em desenvolvimento | Análise, cache, viewport e geometria; ainda sem painter GUI |
| Exportação WAV | Não iniciado | Renderização offline ainda não implementada |
| Gravação | Não iniciado | Captura/fluxo de gravação ainda não entregue |
| Interface desktop | Não iniciado | Layout disponibilizado ainda precisa ser conectado |
| Executável e instalador | Não iniciado | Sem `VM SOUND.exe` e sem `VM-SOUND-Setup.exe` |

## Validação conhecida

- A PR #6 reportou um compile/smoke isolado com GCC 14.2 para o mixer. Seus 13 casos Catch2 não foram executados localmente; não há validação MSVC/CTest bem-sucedida registrada para aquele head.
- A PR #7 registra 185 casos Catch2 em 19 arquivos CMake, mas declara explicitamente que não foi executado build completo do repositório, MSVC x64, Catch2 ou CTest.
- O workflow Windows pós-integração associado ao commit `562b2353c9989db1f7a5054ed16e879a169c585c` terminou em falha. A consulta de logs do job retornou 404 e não forneceu etapas; a causa permanece indeterminada.
- Nenhum teste físico de áudio WASAPI, fluxo end-to-end com interface, exportação WAV, instalação limpa ou desinstalação foi realizado nesta integração.

## Próximas prioridades

1. Diagnosticar a falha do Windows CI e executar build MSVC/CTest assim que o runner estiver disponível.
2. Integrar seletivamente as melhorias exclusivas da PR #3 sem sobrescrever o lifecycle mais recente do graph.
3. Implementar renderizador/exportação offline WAV com progresso, cancelamento e falha explícita.
4. Conectar o layout de interface existente às APIs de projeto, transporte, mixer e timeline.
5. Validar o primeiro fluxo ponta a ponta no Windows.
6. Empacotar o aplicativo e testar o instalador real.

**Regra de status:** código integrado não significa código validado, e teste registrado não significa teste aprovado.
