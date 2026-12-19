# VM SOUND 0.1.5 — interface nativa derivada da referência visual

A pasta `ui/` guarda a referência original em HTML/CSS/JavaScript. Ela é a especificação visual e comportamental usada na implementação do aplicativo Windows; **não é carregada pelo executável**.

## Como a referência é convertida

A estrutura de `ui/index.html` é traduzida para uma árvore real de componentes Qt Widgets:

- Elementos estruturais (`header`, `nav`, `main`, `aside`, `footer`) tornam-se widgets e layouts Qt.
- Regras de `css/app.css` são reproduzidas com Qt Style Sheets, métricas e desenho customizado.
- Controles e eventos descritos nos arquivos JavaScript tornam-se sinais e slots/callbacks C++.
- Operações de projeto e áudio continuam conectadas diretamente ao `AudioApplication`, sem uma camada de navegador.

Portanto, o aplicativo final é composto por controles nativos do Windows/Qt. Não usa WebView2, navegador, HTML em runtime nem Node.js.

## Organização da implementação instalada

```text
src/ui/
├── native_main.cpp
├── desktop_main_window.hpp
├── desktop_main_window.cpp
├── project_overview_ribbon.hpp
└── project_overview_ribbon.cpp
```

A janela, navegação, editor, mixer, inspetor, transporte e telas são implementados com Qt Widgets. A faixa de visão geral da tela Projeto é desenhada por C++ usando os envelopes de waveform produzidos pelo motor; nenhum sinal visual de áudio é fabricado.

## Arquivos de referência

```text
ui/
├── index.html
├── css/app.css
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

Os scripts de prévia no navegador são consultados para entender o comportamento pretendido, mas não são dependências do executável. Funcionalidades indisponíveis no motor nativo não devem ser simuladas apenas para fazer a tela parecer funcional.

## Dependências e distribuição

O target Windows usa Qt 6.12.1 por ligação dinâmica. O workflow executa `windeployqt` para incluir as DLLs e o plugin de plataforma necessários. As licenças Qt LGPLv3 e os avisos de terceiros são distribuídos em `third_party/licenses/`.
