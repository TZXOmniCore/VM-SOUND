# VM SOUND — status atual

Last updated: 2026-12-12

## Integrações concluídas na main

- **PR #6 — Stereo Mixer Core:** merged em 2026-12-11. Mixer estéreo de 32 canais, ganho, pan, mute, solo e medidores Peak/RMS.
- **PR #7 — Audio Graph / Playback / Timeline / Projects / Waveform:** merged em 2026-12-11. Integra o graph de até 32 tracks, clip playback e seek, até 64 regiões por track, WAV/AIFF, projeto schema 6 (migração de schemas 1–5), ganho/fades de região e configurações persistentes de EQ e compressor, waveform analysis/cache/viewport/geometry e layout/hit-test de timeline.
- **PR #3 — melhorias seletivas:** persistência de projeto com abertura/replace mais segura e operações relativas a diretórios, validação/preflight JSON com limites, bits válidos PCM extensible, melhorias do decoder WAV, WASAPI lifecycle/format/buffer/endpoint notification/failure classification, exposição do estado do backend até AudioApplication, smoke tool de playback WAV e testes de regressão adicionais. A implementação antiga de playback e engine não foi copiada sobre a versão mais nova da PR #7. PR #3 foi encerrada como substituída.

## Estado do produto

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
| Gravação | Em desenvolvimento | Fila SPSC pré-alocada, captura no grafo, worker WAV Float32 e API de start/stop integrados; API de finalização importa o take em Media/Imported, cria região na faixa escolhida e salva o projeto. WASAPI padrão continua somente saída; falta captura física do microfone, GUI de gravação e validação no Windows |
| Interface desktop | Não iniciado | Layout existente ainda não conectado |
| Executável de produto | Não iniciado | Não existe ainda `VM SOUND.exe` para usuário final |
| Instalador | Não iniciado | Não existe ainda `VM-SOUND-Setup.exe` |

## Inventário e validação

- A suíte Catch2 está registrada no CMake; além de EQ/compressor e persistência schema 6, foram registrados testes do gravador WAV (canais intercalados, integridade do cabeçalho, rejeição de perda de frames, proteção contra sobrescrita e tap no grafo) e da API da aplicação com backend de captura simulado. Nenhum desses novos casos foi confirmado como aprovado.
- O workflow mais recente, run **#48999968062** / **#506** (commit `eab8b88`, validação prévia e tratamento de exceções da inserção de gravação), terminou com falha nos jobs **MSVC x64 / CMake / Catch2** e **Linux / POSIX project persistence**. Os downloads de ambos os logs retornaram `404 BlobNotFound`, então não há diagnóstico técnico disponível.
- O HEAD atual integra EQ/compressor por faixa, persistência schema 6, gravação WAV Float32, API de início/finalização, importação do take como mídia, criação de região e salvamento do projeto. Há testes registrados para arquivo WAV, backend simulado, inserção na timeline, conversão 48 kHz→44,1 kHz e rejeição de posição inválida; nenhum desses novos testes está confirmado como aprovado. Não há build MSVC nem execução completa de CTest confirmados para este snapshot.
- O tool `vmsound_wav_playback_smoke.exe` é um teste de desenvolvimento opt-in. Ele decodifica um WAV e tenta reproduzi-lo no dispositivo Windows padrão; não é a interface do produto nem substitui um teste físico executado.
- Não houve validação física de áudio, build MSVC bem-sucedido do snapshot atual, execução completa de CTest, instalação limpa, exportação WAV no Windows, teste de GUI, nem teste de instalação/desinstalação.

## Próximas prioridades

1. Obter uma execução de build/teste reproduzível e diagnosticar separadamente as falhas do Windows e Linux.
2. Implementar captura WASAPI de entrada e sincronização com renderização; validar gravação física de microfone no Windows.
3. Registrar takes concluídos como ativos de mídia/regiões do projeto, permitindo waveform, edição não destrutiva e salvamento/reabertura.
4. Conectar gravação, transporte, mixer, EQ, compressor, waveform e exportação ao host desktop funcional.
5. Só então empacotar o executável e instalador e validar o pacote instalado.

**Regra de status:** código integrado não significa código validado; teste registrado não significa teste aprovado; smoke tool não significa produto entregue.
