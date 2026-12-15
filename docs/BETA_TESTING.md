# VM SOUND Beta 0.1.5 — guia de teste

## Requisitos

- Windows 10/11 x64.
- Dispositivo de saída de áudio compatível com WASAPI compartilhado.
- Microfone/entrada de áudio compatível com WASAPI para validar gravação.

O instalador leva as bibliotecas gráficas Qt necessárias dentro da pasta do aplicativo. Não é necessário instalar navegador ou WebView2.

## Primeiro uso

1. Instale `VM-SOUND-Beta-0.1.5-Windows-x64-Setup.exe`.
2. Abra o atalho **VM SOUND Beta**.
3. O aplicativo cria um projeto inicial em `%LOCALAPPDATA%\VM SOUND\Projects`.
4. Use **Importar áudio** ou **Abrir** para trazer WAV, AIFF e formatos comprimidos reconhecidos pelo Windows (por exemplo MP3, AAC/M4A, WMA e, quando houver decoder instalado, FLAC/OGG/Opus). Os arquivos são copiados sem conversão para a pasta de mídia do projeto; o projeto guarda apenas as referências e os dados de edição.
5. Use **Play**, **Pause** e **Stop** para testar reprodução pelo motor C++/WASAPI.
6. Ajuste ganho, pan, mute/solo no Mixer e EQ/compressor na tela Efeitos.
7. Use o botão vermelho de gravação no transporte para gravar a entrada WASAPI. A gravação finalizada é adicionada à faixa selecionada no cursor global.
8. Use **Exportar WAV** para renderizar o projeto pelo exportador C++ (PCM16, PCM24, PCM32 ou Float32).
9. Salve o projeto e feche/reabra o aplicativo para confirmar persistência.

## O que avaliar

- Inicialização da interface nativa C++ e carregamento do projeto.
- Reprodução sem estalos, travamento ou perda de sincronismo.
- Alterações de gain/pan/mute/solo com o áudio em reprodução.
- Resposta audível do EQ e do compressor.
- Importação de MP3/WAV/AIFF e dos formatos comprimidos habilitados no Windows, persistência dos arquivos originais e reabertura do projeto.
- Gravação WASAPI, finalização do take e inserção no cursor global.
- Exportação WAV, integridade do arquivo e duração final.
- Comportamento com o dispositivo de áudio desconectado ou alterado.

## Limitações conhecidas desta beta

- A visualização de waveform nativa ainda não foi conectada à timeline; as regiões de mídia são identificadas visualmente sem desenhar amostras reais.
- O motor usa o endpoint WASAPI padrão de saída e o endpoint padrão de captura; a UI ainda não oferece seletor de dispositivos.
- A configuração inicial usa saída estéreo, 48 kHz e buffer solicitado de 512 quadros; WASAPI pode negociar a configuração efetiva.
- O fluxo de gravação beta captura uma entrada mono padrão. Interfaces com múltiplas entradas ainda precisam de validação específica.
- Separação musical por IA, Voice Lab, transformação avançada de voz, áudio espacial/8D/surround e masterização avançada continuam fora do escopo validado desta versão.
- O CI verifica compilação, testes automatizados e construção do instalador, mas não substitui teste físico de latência, driver, microfone e saída de áudio em computadores reais.

## Onde ficam os dados

O aplicativo nativo e suas bibliotecas ficam na pasta de instalação. A pasta `ui/` do repositório é somente uma referência visual e não é carregada pelo executável. Projetos, perfil WebView2 e gravações ficam em `%LOCALAPPDATA%\VM SOUND`. O desinstalador remove o aplicativo e os atalhos, mas preserva esses dados de usuário.


## Interface nativa C++ — migração da versão 0.1.5

A interface de produção é construída com Qt Widgets em C++. O aplicativo não carrega HTML, CSS, JavaScript, WebView2 ou Node.js no runtime. A antiga pasta `ui/` permanece no repositório somente como referência do layout original.

A janela nativa preserva as áreas principais da composição visual de referência: cabeçalho, navegação lateral, área de trabalho por páginas, inspetor de propriedades, timeline, mixer e transporte inferior. Os controles são widgets nativos; a timeline é desenhada pelo próprio aplicativo.

A distribuição usa Qt 6.12.1 por ligação dinâmica. Consulte `third_party/licenses/Qt-THIRD-PARTY-NOTICE.txt` e `third_party/licenses/Qt-LGPL-3.0.txt` para os termos e obrigações de terceiros. A manutenção da conformidade LGPLv3 e da disponibilização do código-fonte correspondente das bibliotecas Qt é condição para distribuir essa build.
