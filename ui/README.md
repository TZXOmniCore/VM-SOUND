# VM SOUND 0.1.5 — interface desktop

A pasta `ui` contém a interface real do aplicativo Windows. O executável C++
hospeda `index.html` em Microsoft Edge WebView2 por meio do host virtual local
`https://vmsound.local/`. Não existe uma segunda janela HTML, uma aba de navegador
ou um runtime Node.js separado.

## Estrutura

```text
ui/
├── index.html       # shell visual e pontos de montagem da aplicação
├── css/
│   └── app.css      # tema, grade, componentes e layout do editor
└── js/
    ├── 00-util.js
    ├── 10-project-model.js
    ├── 20-demo-audio.js
    ├── 30-preview-audio.js
    ├── 40-meters-waveform.js
    ├── 50-controls.js
    ├── 60-views.js
    ├── 62-view-fx.js
    ├── 64-view-export.js
    ├── 70-actions.js
    └── 90-native-bridge.js
```

## Responsabilidades

- `index.html`: mantém o layout principal original em HTML — barra superior,
  navegação lateral, área central, inspetor e transporte. Os botões reais de
  minimizar, maximizar e fechar pertencem à moldura nativa do Windows; a página
  não desenha uma segunda cópia.
- `css/app.css`: fonte única de estilos, dimensões e componentes visuais.
- `js/00-util.js`: utilitários, formatação e SVGs inline.
- `js/10-project-model.js`: modelo e validação do documento de projeto.
- `js/20-demo-audio.js` e `js/30-preview-audio.js`: modo de demonstração do
  navegador, não usado para processamento de áudio no executável instalado.
- `js/40-meters-waveform.js` e `js/50-controls.js`: medidores e controles visuais.
- `js/60-views.js`, `js/62-view-fx.js` e `js/64-view-export.js`: telas do projeto,
  editor, mixer, mídia, efeitos e exportação.
- `js/70-actions.js`: ações de UI e modo de prévia.
- `js/90-native-bridge.js`: ponte de comandos para o motor C++ nativo. No app
  instalado, projeto, transporte, importação, gravação e exportação passam pelo C++.

## Integração e empacotamento

O host em `src/app/windows_main.cpp` registra a pasta `ui` como um virtual-host
WebView2 e navega para `https://vmsound.local/index.html`. O CMake copia a pasta
`ui` ao lado de `vmsound.exe`; o instalador NSIS inclui esses recursos junto do
executável. Portanto, o HTML/CSS/JS é a interface do aplicativo, não um site
externo. Não é necessário instalar Node.js.

Não mover `index.html`, `css/` ou `js/` sem atualizar a cópia de pós-build, o
mapeamento virtual do WebView2 e as regras de empacotamento.
