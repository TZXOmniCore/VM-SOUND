# VM SOUND 0.1.5 — Importação e formato de projeto

## Áudio não é documento de projeto

O VM SOUND não converte a música do usuário para um formato de áudio proprietário. Os arquivos-fonte permanecem nos seus formatos originais dentro de `Media/Imported`. O arquivo `.vmsproj` é somente o documento da sessão: guarda faixas, regiões, posições, parâmetros de edição e referências aos arquivos de mídia.

A decodificação para PCM Float32 acontece em memória para permitir reprodução e processamento. Ela não substitui nem sobrescreve o arquivo original.

## Formatos de entrada

| Formato | Caminho de decodificação | Observação |
|---|---|---|
| WAV | Decoder nativo | RIFF/WAVE PCM 8/16/24/32-bit e IEEE Float32; WAV comprimido, RIFX e RF64 não estão cobertos pelo decoder nativo atual. |
| AIFF | Decoder nativo | AIFF PCM sem compressão. |
| MP3 | Decoder embutido miniaudio; Media Foundation como fallback | Não depende da instalação de um codec MP3 separado quando o decoder embutido reconhece o stream. |
| AAC / M4A / MP4 (áudio) | Windows Media Foundation | Depende do transform instalado; MP4 é tratado como contêiner e somente o stream de áudio é importado. |
| WMA / ASF | Windows Media Foundation | Depende do transform instalado. |
| FLAC / OGG / OGA | Decoder embutido miniaudio; Media Foundation como fallback | Decodificação embutida, com fallback do Windows para variantes não reconhecidas. |\n| AAC / M4A / MP4 (áudio), WMA / ASF, Opus, CAF, AIFF-C | Windows Media Foundation | A extensão é reconhecida, mas a abertura só funciona quando há um decoder compatível instalado no Windows. |

O seletor de arquivos inclui MP3, WAV, AIFF, FLAC, Ogg/Vorbis, AAC/M4A, WMA e Opus, além da opção **Todos os arquivos**. Isso não significa que todo arquivo seja áudio: contêineres ou codecs sem decoder retornam uma mensagem explícita, sem inserção parcial na sessão.

## Regras de importação

- A importação valida o conteúdo decodificado; a extensão sozinha não torna um arquivo válido.
- A mídia é copiada para a pasta do projeto antes de ser referenciada pela sessão.
- O decoder executa fora do callback de áudio.
- A implementação atual entrega mono ou estéreo ao grafo de playback. Fontes multicanal são convertidas para, no máximo, dois canais pelo transform do Windows quando disponível; caso o codec não consiga fazê-lo, a importação falha com diagnóstico.
- Os limites de tamanho do arquivo e de memória decodificada continuam ativos para proteger a estabilidade do aplicativo.

## Interface desktop

A interface oficial continua sendo o HTML/CSS/JavaScript existente em `ui/`. O host nativo C++ usa WebView2 para renderizá-la dentro da janela do VM SOUND; não deve abrir uma janela de navegador externa nem duplicar a interface em outro framework. O Node.js/Electron não faz parte da arquitetura atual e não será introduzido apenas para exibir o HTML.

A janela nativa deve manter apenas um conjunto de controles de janela. Controles de abas, painéis ou faixas dentro do HTML têm funções próprias e não podem duplicar fechar/minimizar/maximizar a janela desktop.
