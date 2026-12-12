# VM SOUND — status atual

Last updated: 2026-12-12

## Integrações concluídas na main

- **PR #6 — Stereo Mixer Core:** merged em 2026-12-11. Mixer estéreo de 32 canais, ganho, pan, mute, solo e medidores Peak/RMS.
- **PR #7 — Audio Graph / Playback / Timeline / Projects / Waveform:** merged em 2026-12-11. Integra o graph de até 32 tracks, clip playback e seek, até 64 regiões por track, WAV/AIFF, projeto schema 4, ganho/fades de região, waveform analysis/cache/viewport/geometry e layout/hit-test de timeline.
- **PR #3 — melhorias seletivas:** persistência de projeto com abertura/replace mais segura e operações relativas a diretórios, validação/preflight JSON com limites, bits válidos PCM extensible, melhorias do decoder WAV, WASAPI lifecycle/format/buffer/endpoint notification/failure classification, exposição do estado do backend até AudioApplication, smoke tool de playback WAV e testes de regressão adicionais. A implementação antiga de playback e engine não foi copiada sobre a versão mais nova da PR #7. PR #3 foi encerrada como substituída.

## Estado do produto

| Área | Estado | Limite conhecido |
|---|---|---|
| Mixer DSP | Em desenvolvimento | Núcleo integrado; precisa de validação e conexão com a GUI |
| Equalizador paramétrico | Em desenvolvimento | DSP bell de 8 bandas integrado por faixa antes do mixer; parâmetros persistidos no schema 5 e restaurados ao abrir o projeto; automação/suavização de parâmetros e GUI pendentes |
| Audio graph | Em desenvolvimento | Até 32 tracks estéreo; sem buses/sends avançados |
| Playback/transporte | Em desenvolvimento | APIs integradas; ainda sem teste físico ponta a ponta confirmado |
| Importação WAV | Em desenvolvimento | PCM/IEEE Float nos formatos suportados |
| Importação AIFF | Em desenvolvimento | AIFF PCM sem compressão |
| Projetos/persistência | Em desenvolvimento | Schema 4 e hardening integrados; falta fluxo visual completo |
| Timeline/regiões | Em desenvolvimento | Até 64 regiões por track; alterações estruturais exigem engine parado |
| Ganho/fades de região | Em desenvolvimento | Ganho e fades lineares; sem automação avançada |
| Waveform | Em desenvolvimento | Análise/cache/viewport/geometry; painter GUI ainda ausente |
| Diagnóstico WASAPI | Em desenvolvimento | Classificação assíncrona e notificação de endpoint; hardware ainda não validado |
| Exportação WAV | Em desenvolvimento | Renderizador offline integrado: PCM 16/24/32 e Float32, progresso, cancelamento e publicação atômica; falta build/teste integrado e conexão à GUI |
| Gravação | Não iniciado | Captura/fluxo de gravação ainda não entregue |
| Interface desktop | Não iniciado | Layout existente ainda não conectado |
| Executável de produto | Não iniciado | Não existe ainda `VM SOUND.exe` para usuário final |
| Instalador | Não iniciado | Não existe ainda `VM-SOUND-Setup.exe` |

## Inventário e validação

- A suíte Catch2 está registrada no CMake; seis testes cobrem o DSP paramétrico e três novos testes cobrem persistência, migração schema 4→5 e validação. Nenhum destes novos casos tem aprovação de execução confirmada.
- O workflow acionado após as integrações, run **#48787187883**, terminou com falha tanto no job **MSVC x64 / CMake / Catch2** quanto no job **Linux / POSIX project persistence**. As consultas de logs/etapas retornaram 404/sem conteúdo, portanto a causa técnica permanece indeterminada. Não atribuo a falha a um erro específico sem logs.
- O commit atual inclui também a consulta do formato negociado e do diagnóstico do backend através de AudioEngine, AudioRuntimeService e AudioApplication; esse commit posterior ainda precisa de uma nova compilação integrada.
- O tool `vmsound_wav_playback_smoke.exe` é um teste de desenvolvimento opt-in. Ele decodifica um WAV e tenta reproduzi-lo no dispositivo Windows padrão; não é a interface do produto nem substitui um teste físico executado.
- Não houve validação física de áudio, build MSVC bem-sucedido do snapshot atual, execução completa de CTest, instalação limpa, exportação WAV no Windows, teste de GUI, nem teste de instalação/desinstalação.

## Próximas prioridades

1. Obter uma execução de build/teste reproduzível e diagnosticar separadamente as falhas do Windows e Linux.
2. Validar o novo renderizador offline WAV em MSVC/Linux e ligar seu progresso/cancelamento à GUI.
3. Conectar o layout existente às APIs de projeto, transporte, mixer, regiões e waveform.
4. Implementar o host desktop funcional e gravar o primeiro fluxo end-to-end no Windows.
5. Só então empacotar o executável e instalador e validar o pacote instalado.

**Regra de status:** código integrado não significa código validado; teste registrado não significa teste aprovado; smoke tool não significa produto entregue.
