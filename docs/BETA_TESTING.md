# VM SOUND Beta 0.1.5 — guia de teste

## Requisitos

- Windows 10/11 x64.
- Dispositivo de saída de áudio compatível com WASAPI compartilhado.
- Microfone/entrada de áudio compatível com WASAPI para validar gravação.

O instalador leva as bibliotecas gráficas Qt necessárias dentro da pasta do aplicativo. Não é necessário instalar navegador, WebView2 ou Node.js.

## Primeiro uso

1. Instale `VM-SOUND-Beta-0.1.5-Windows-x64-Setup.exe`.
2. Abra o atalho **VM SOUND Beta**.
3. O aplicativo cria um projeto inicial em `%LOCALAPPDATA%\VM SOUND\Projects`.
4. Use **Importar áudio** ou **Abrir** para trazer WAV, AIFF e formatos comprimidos reconhecidos pelo Windows (por exemplo MP3, AAC/M4A, WMA e, quando houver decoder instalado, FLAC/OGG/Opus). Os arquivos são copiados sem conversão para a pasta de mídia do projeto; o projeto guarda as referências e os dados de edição.
5. Use **Play**, **Pause** e **Stop** para testar reprodução pelo motor C++/WASAPI.
6. Ajuste ganho, pan, mute/solo no Mixer e EQ/compressor na tela Efeitos.
7. Selecione uma região no Editor. Arraste o centro para movê-la e arraste uma das bordas para cortar o início ou o final.
8. Com uma região selecionada, altere no inspetor o início na timeline, a duração, o ganho do clip, o fade-in e o fade-out. A soma dos fades não pode exceder a duração da região.
9. Teste essas edições com o transporte parado, tocando e pausado. O aplicativo para o engine para aplicar a alteração estrutural, salva o projeto e tenta restaurar as posições e os estados anteriores das faixas.
10. Use o botão vermelho de gravação no transporte para gravar a entrada WASAPI. A gravação finalizada é adicionada à faixa selecionada no cursor global.
11. Use **Exportar WAV** para renderizar o projeto pelo exportador C++ (PCM16, PCM24, PCM32 ou Float32).
12. Salve o projeto, feche/reabra o aplicativo e confirme que as regiões, fades, mixer e parâmetros de efeitos persistem.

## O que avaliar

- Inicialização da interface nativa C++ e carregamento do projeto.
- Navegação entre Projeto, Editor, Mixer, Mídia, Efeitos, Exportar e Motor.
- Reprodução sem estalos, travamento ou perda de sincronismo.
- Alterações de gain/pan/mute/solo com o áudio em reprodução.
- Resposta audível do EQ e do compressor.
- Importação de MP3/WAV/AIFF e dos formatos comprimidos habilitados no Windows, persistência dos arquivos originais e reabertura do projeto.
- Seleção, movimentação e corte de regiões; limites de origem da mídia; alteração de início, duração, ganho e fades pelo inspetor.
- Comportamento de parar/retomar o engine e de restaurar posições e estados de faixas após uma edição de região.
- Forma de onda desenhada a partir da análise em segundo plano, incluindo zoom e regiões longas.
- Gravação WASAPI, finalização do take e inserção no cursor global.
- Exportação WAV, integridade do arquivo e duração final.
- Comportamento com o dispositivo de áudio desconectado ou alterado.

## Limitações conhecidas desta beta

- A interface possui as operações básicas de mover e cortar regiões, mais campos de início, duração, ganho e fades. Não há ainda ferramentas completas de edição como automação, undo/redo de operações de clip, slip-edit e edição avançada em lote.
- O motor usa o endpoint WASAPI padrão de saída e o endpoint padrão de captura; a UI ainda não oferece seletor de dispositivos.
- A configuração inicial usa saída estéreo, 48 kHz e buffer solicitado de 512 quadros; WASAPI pode negociar a configuração efetiva.
- O fluxo de gravação beta captura uma entrada mono padrão. Interfaces com múltiplas entradas ainda precisam de validação específica.
- Separação musical por IA, Voice Lab, transformação avançada de voz, áudio espacial/8D/surround e masterização avançada continuam fora do escopo desta versão.
- O CI verifica compilação, testes automatizados e construção do instalador, mas não substitui teste físico de latência, driver, microfone e saída de áudio em computadores reais.

## Onde ficam os dados

O aplicativo nativo e suas bibliotecas ficam na pasta de instalação. A pasta `ui/` do repositório é somente uma referência visual e não é carregada pelo executável. Projetos, mídias importadas, preferências e gravações ficam separados da instalação em `%LOCALAPPDATA%\VM SOUND`. O desinstalador remove o aplicativo e os atalhos, mas preserva esses dados de usuário.

## Interface nativa C++ — migração da versão 0.1.5

A interface de produção é construída com Qt Widgets em C++. O aplicativo não carrega HTML, CSS, JavaScript, WebView2 ou Node.js no runtime. A antiga pasta `ui/` permanece no repositório somente como referência visual do layout original.

A janela nativa preserva as áreas principais da composição visual de referência: cabeçalho, navegação lateral, área de trabalho por páginas, inspetor de propriedades, timeline, mixer e transporte inferior. A timeline é desenhada pelo próprio aplicativo e exibe os picos de waveform recebidos do serviço de análise em segundo plano.

A distribuição usa Qt 6.12.1 por ligação dinâmica. Consulte `third_party/licenses/Qt-THIRD-PARTY-NOTICE.txt` e `third_party/licenses/Qt-LGPL-3.0.txt` para os termos e obrigações de terceiros. A manutenção da conformidade LGPLv3 e da disponibilização do código-fonte correspondente das bibliotecas Qt é condição para distribuir essa build.

## Validação automatizada desta revisão

A execução **Foundation CI #49648615325**, no commit `033cc927e18c769d61284c89aaa337546b5a2433`, passou nos jobs Linux e Windows. O job Windows compilou o executável nativo, os três smoke tools, executou Catch2, empacotou as bibliotecas Qt e gerou o instalador NSIS. Isso comprova a compilação e os testes automatizados registrados; não substitui a validação física de áudio em um computador Windows.
