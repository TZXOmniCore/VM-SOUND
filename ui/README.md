# VM SOUND 0.1.5 — referência visual HTML

A pasta `ui/` contém a versão HTML/CSS/JavaScript usada como **referência visual e protótipo histórico** do VM SOUND. Ela não é carregada pelo aplicativo Windows distribuído na beta 0.1.5.

A interface de produção foi reconstruída em C++ com Qt Widgets. O executável não inicia WebView2, não carrega `index.html` e não depende de navegador ou Node.js.

## Interface de produção

Os arquivos da interface nativa estão em:

```text
src/ui/
├── native_main.cpp             # entrada do aplicativo Windows nativo
├── desktop_main_window.hpp     # declaração da janela e dos controles
└── desktop_main_window.cpp     # composição visual, páginas e interações
```

O target `vmsound` é criado pelo CMake e vinculado a `Qt6::Widgets`. A janela usa componentes de desktop: janela principal, botões, campos numéricos, tabelas, sliders, painéis, páginas e áreas roláveis. A timeline é desenhada em C++ e apresenta regiões e waveform.

## O que a referência HTML contém

```text
ui/
├── index.html
├── css/
│   └── app.css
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

- `index.html`: estrutura original que serviu de referência para cabeçalho, navegação, área central, inspetor e transporte.
- `css/app.css`: dimensões, cores, hierarquia visual, timeline, mixer, transporte e estilos dos painéis.
- `js/60-views.js` e os arquivos de tela: especificação de conteúdo e comportamento visual que orientou a reconstrução nativa.
- Os scripts de prévia permanecem apenas como parte do protótipo; não são dependências do executável nativo.

## Regras de manutenção

- Não voltar a conectar `ui/index.html` ao executável de produção.
- Não copiar `ui/` para o diretório de instalação.
- Alterações na interface instalada devem ser feitas em `src/ui/desktop_main_window.cpp` e `src/ui/desktop_main_window.hpp`.
- Ao alterar a interface nativa, preserve o vínculo com a API C++ de `AudioApplication`; não substitua operações reais de projeto, áudio ou exportação por simulações em JavaScript.
- A pasta HTML pode ser consultada para comparar conteúdo, dimensões, cores e hierarquia visual, mas não é a implementação executada pelo usuário.

## Dependências e distribuição

O target Windows usa Qt 6.12.1 por ligação dinâmica. O workflow executa `windeployqt` para copiar as DLLs e o plugin de plataforma necessários, e o instalador NSIS inclui os avisos de terceiros. Consulte `third_party/licenses/Qt-THIRD-PARTY-NOTICE.txt` e `third_party/licenses/Qt-LGPL-3.0.txt`; as obrigações LGPLv3 continuam aplicáveis à distribuição das bibliotecas Qt.
