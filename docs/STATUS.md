# VM SOUND — status atual

Last updated: 2026-12-15

## Integrações concluídas na main

- **PR #6 — Stereo Mixer Core:** merged em 2026-12-11. Mixer estéreo de 32 canais, ganho, pan, mute, solo e medidores Peak/RMS.
- **PR #7 — Audio Graph / Playback / Timeline / Projects / Waveform:** merged em 2026-12-11. Integra o graph de até 32 tracks, clip playback e seek, até 64 regiões por track, WAV/AIFF, projeto schema 6 (migração de schemas 1–5), ganho/fades de região e configurações persistentes de EQ e compressor, waveform analysis/cache/viewport/geometry e layout/hit-test de timeline.
- **PR #3 — melhorias seletivas:** persistência de projeto com abertura/replace mais segura e operações relativas a diretórios, validação/preflight JSON com limites, bits válidos PCM extensible, melhorias do decoder WAV, WASAPI lifecycle/format/buffer/endpoint notification/failure classification, exposição do estado do backend até AudioApplication, smoke tool de playback WAV e testes de regressão adicionais. A implementação antiga de playback e engine não foi copiada sobre a versão mais nova da PR #7. PR #3 foi encerrada como substituída.

## Estado do produto na main em 12/12/2026 (referência histórica)

| Área | Estado | Limite conhecido |
|---|---|---|
| Mixer DSP | Em desenvolvimento | Núcleo integrado; precisa de validação e conexão com a GUI |
| Equalizador paramétrico | Em desenvolvimento | DSP bell de 8 bandas integrado por faixa antes do mixer; parâmetros persistidos no schema 6 (introduzidos no schema 5), restaurados ao abrir e sincronizados ao editar; automação de parâmetros e GUI pendentes; mudanças de coeficientes usam crossfade de 128 frames |
| Compressor estéreo | Em desenvolvimento | Compressor linked-peak por faixa após EQ e antes do mixer; threshold, ratio, attack, release, soft knee e makeup gain; persistência por faixa no schema 6; automação e GUI pendentes |
| Audio graph | Em desenvolvimento | Até 32 tracks estéreo; sem buses/sends avançados |
| Playback/transporte | Em desenvolvimento | APIs integradas; ainda sem teste físico ponta a ponta confirmado |
| Importação WAV | Em desenvolvimento | PCM/IEEE Float nos formatos suportados |
| Importação AIFF | Em desenvolvimento | AIFF PCM sem compressão |
| Projetos/persistência | Em desenvolvimento | Schema 6 com migração retrocompatível e hardening; falta fluxo visual completo |
| Timeline/regiões | Em desenvolvimento | Até 64 regiões por track; alterações estruturais exigem engine parado |
| Ganho/fades de região | Em desenvolvimento | Ganho e fades lineares; sem automação avançada |
| Waveform | Em desenvolvimento | Análise/cache/viewport/geometry; painter GUI ainda ausente |
| Diagnóstico WASAPI | Em desenvolvimento | Classificação assíncrona e notificação de endpoint; hardware ainda não validado |
| Exportação WAV | Em desenvolvimento | Renderizador offline integrado: PCM 16/24/32 e Float32, progresso, cancelamento e publicação atômica; falta build/teste integrado e conexão à GUI |
| Gravação | Em desenvolvimento | Captura WASAPI duplex, enumeração de endpoints, resampler sinc polifásico, FIFO com ajuste de deriva, falha fechada em underflow/overflow/DATA_DISCONTINUITY, WAV + inserção na timeline, pico/RMS de entrada e monitoramento de entrada por faixa antes dos inserts. Falta validar em microfone físico, UI de endpoint, record-arm/punch, medidores visuais e GUI |
| Interface desktop | Não iniciado | Layout existente ainda não conectado |
| Executável de produto | Não iniciado | Não existe ainda `VM SOUND.exe` para usuário final |
| Instalador | Não iniciado | Não existe ainda `VM-SOUND-Setup.exe` |

## Inventário e validação do snapshot de main em 12/12/2026

- A suíte Catch2 contém cobertura registrada para: gravador WAV/fila, ciclo de vida da gravação, inserção na timeline, conversão PCM, notificações de endpoint, proteção contra falha do backend, tabela sinc polifásica, medidores de entrada por canal e monitoramento por faixa no grafo e na API da aplicação. Nenhum desses novos casos tem aprovação de execução confirmada.
- O workflow mais recente, run **#49027602288** / **#518** (commit `12196c5`, monitoramento de entrada por faixa), terminou com falha nos jobs **MSVC x64 / CMake / Catch2** e **Linux / POSIX project persistence**. Ambos os downloads de log retornaram `404 BlobNotFound`; a causa técnica permanece indeterminada.
- O componente de resampling foi compilado em um harness C++20 isolado com GCC 14.2 e warnings `-Wall -Wextra -Wpedantic -Wconversion -Wshadow`. Foram aprovados no harness: normalização DC (erro máximo aproximado (1.8\times10^{-8})), atenuação fora da banda ((2.3\times10^{-6}) de pico no caso testado), limite de 2048 taps em 384 kHz→8 kHz e limpeza de estado após taxa inválida. Isso não equivale a compilar o target CMake completo ou o backend Windows.
- O HEAD atual integra captura WASAPI duplex, enumeração e passagem de endpoint IDs, conversão PCM, resampler sinc polifásico, FIFO adaptativa, gravação WAV, inserção na timeline, proteção contra falha, smoke tool Windows opt-in, medidores de pico/RMS por entrada e monitoramento de entrada por faixa antes de EQ/compressor/mixer. Nenhum build MSVC ou CTest completo foi confirmado; o smoke tool continua sem execução em microfone físico.
- O tool `vmsound_wav_playback_smoke.exe` é um teste de desenvolvimento opt-in. Ele decodifica um WAV e tenta reproduzi-lo no dispositivo Windows padrão.
- O tool `vmsound_wasapi_capture_smoke.exe` é um teste opt-in que enumera endpoints, abre render+capture e mede frames/pico/RMS; requer sinal de microfone. Ambos são diagnósticos de desenvolvimento, não a interface do produto, e ainda não foram executados como validação de hardware.
- Não houve validação física de áudio/captura, build MSVC bem-sucedido do snapshot atual, execução completa de CTest, teste de sincronização duplex em sessões longas, instalação limpa, exportação WAV no Windows, teste de GUI, nem teste de instalação/desinstalação.

## Próximas prioridades do snapshot de main

1. Obter uma execução de build/teste reproduzível e diagnosticar separadamente as falhas do Windows e Linux.
2. Recuperar logs de CI ou reproduzir build MSVC localmente; resolver os erros concretos antes de declarar o backend estável.
3. Executar `vmsound_wasapi_capture_smoke.exe` em Windows real com microfones e interfaces diferentes; verificar níveis, latência, drift, resposta de frequência do resampler, endpoint removido, buffer overflow e takes longos.
4. Implementar seleção visual de entrada/saída, record-arm, monitoring, medidores de entrada e controles de gravação na GUI; depois ligar os fluxos de projeto, mixer, EQ, compressor, waveform e exportação.
5. Só então empacotar o executável e instalador e validar instalação, gravação, exportação e desinstalação.

**Regra de status:** código integrado não significa código validado; teste registrado não significa teste aprovado; smoke tool não significa produto entregue. Os medidores de entrada publicam o último bloco de dispositivo, não LUFS, loudness integrado nem medição de mastering.


## Beta 0.1.5 — estado da branch de desenvolvimento em 15/12/2026

**Branch:** `development/0.1.5`  
**Pull request:** [#9 — beta: validate VM SOUND desktop 0.1.5 native interface](https://github.com/TZXOmniCore/VM-SOUND/pull/9) — permanece aberto como draft; não foi integrado à `main`.  
**HEAD validado:** `033cc927e18c769d61284c89aaa337546b5a2433`.

### Interface nativa

A interface de produção da beta foi reconstruída em C++ com Qt 6.12.1 / Qt Widgets. O executável não carrega HTML, CSS, JavaScript ou WebView2 no runtime. A pasta `ui/` permanece no repositório somente como referência visual do protótipo anterior.

A janela nativa contém os destinos Projeto, Editor, Mixer, Mídia, Efeitos, Exportar e Motor, além dos indicadores de módulos futuros ainda não disponíveis. A estrutura visual preserva cabeçalho, navegação lateral, área de trabalho, inspetor, timeline, mixer e transporte.

Na timeline desta revisão:
- A análise de waveform é solicitada ao serviço em segundo plano e os picos são desenhados na timeline nativa.
- Uma região pode ser selecionada, movida pelo centro e cortada pelas bordas esquerda/direita.
- O inspetor permite alterar início na timeline, duração, ganho do clip, fade-in e fade-out.
- Alterações estruturais param o engine, aplicam a edição pelo `AudioApplication`, salvam o projeto e tentam restaurar os estados e posições anteriores das faixas.
- Se a persistência falha, a rotina tenta reverter a alteração da região.

### Validação automatizada da beta

A execução **Foundation CI #49648615325** passou nos dois jobs: **Linux / POSIX project persistence** e **MSVC x64 / CMake / Catch2**. No Windows também passaram a compilação do executável nativo, os três smoke tools, Catch2, empacotamento Qt, construção do instalador NSIS 3.13 e upload do artefato.

Artefato publicado:
- Nome: `VM-SOUND-Beta-0.1.5-Windows-x64`
- Artifact ID: `16932010621`
- SHA-256 do artefato: `9ed9015f0246637ce6e1da5a3b5c4680ab0889dd1a0993a10171f6b5b07fd1fa`
- Expiração informada pelo GitHub: 15/03/2027.

**Interpretação do resultado:** a beta compila, passa nos testes automatizados executados pelo workflow e gera o instalador. Isso não comprova a qualidade de áudio, a latência ou o comportamento dos drivers em hardware real; esses testes continuam pendentes.

### Pendências de validação física e limites desta beta

1. Instalação limpa e execução em Windows 10/11 x64 em mais de um computador.
2. Reprodução WASAPI, estabilidade, latência, troca/desconexão de endpoint e sincronismo em sessões longas.
3. Gravação a partir de microfone/interface real, incluindo confirmação do take na timeline.
4. Teste manual de seleção, movimento, corte, fades e persistência de regiões; verificar também a restauração de estados de reprodução e pausa.
5. Exportação WAV e integridade dos arquivos produzidos.
6. Seletor de dispositivos, múltiplas entradas, separação por IA, Voice Lab, transformação avançada de voz, áudio espacial/surround e masterização avançada continuam fora do escopo desta beta.

**Regra de integração:** o CI verde desta branch não significa que a beta foi mesclada à `main`. A PR #9 permanece draft e a `main` não foi alterada por esta entrega.
