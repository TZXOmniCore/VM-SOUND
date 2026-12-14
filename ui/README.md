# VM SOUND - interface (prévia do layout)

Layout de desktop (Windows) do VM SOUND. **Ainda não está conectado ao motor C++**:
o áudio toca no navegador (Web Audio) só para a tela soar. O STATUS.md da main
lista "Interface desktop" como não iniciada; esta pasta é o layout existente.

## Como abrir
Dê duplo clique em `index.html` (Chrome ou Edge). Não precisa de servidor, internet ou instalação.

## Estrutura
| Arquivo | Conteúdo |
|---|---|
| `index.html` | Esqueleto da janela (barra de título, trilho, área principal, painel, transporte) |
| `css/app.css` | Cores, tipografia, grade e componentes |
| `js/00-util.js` | Formatação, ícones |
| `js/10-project-model.js` | Modelo do projeto **esquema 6**: validação, abrir (esquemas 1 a 6) e salvar. Espelha `project_document.hpp` e `project_codec.cpp` |
| `js/20-demo-audio.js` | Áudio de demonstração sintetizado e picos da forma de onda |
| `js/30-preview-audio.js` | Áudio da prévia (regiões com ganho e fades, faixa, saída principal) e transporte |
| `js/40-meters-waveform.js` | Medidores de pico/RMS e forma de onda em mapa de calor |
| `js/50-controls.js` | Fader, knob, avisos e atualização dos parâmetros |
| `js/60-views.js` | Telas: Projeto, Editor (arrastar e cortar regiões), Mixer, Mídia, Motor, painel de propriedades |
| `js/62-view-fx.js` | Tela Efeitos: EQ de 8 bandas (curva) e compressor (curva), com os limites do codec |
| `js/64-view-export.js` | Tela Exportar: mixa em WAV estéreo (PCM 16/24/32 ou Float32) pelo navegador, com progresso e cancelamento |
| `js/70-actions.js` | Demonstração, novo/abrir/salvar, importar WAV, vincular mídia, eventos |

Os scripts são comuns (não módulos) e carregam nessa ordem, para funcionar com `file://`.

## O que é real e o que não é
- **Real:** limites e validações do projeto (iguais ao codec), abrir/salvar esquema 6, migração de 1 a 5, regiões com ganho e fades, saída principal, medidores calculados do áudio.
- **Só na prévia:** o som (navegador, não WASAPI) e o pan (Web Audio, não necessariamente a lei de pan do motor).
- **EQ:** os valores são salvos e soam na prévia por filtros do navegador (aproximação do EQ do motor).
- **Compressor:** valores e curva são salvos, mas o som **não** passa por ele na prévia.
- **Exportar:** a mixagem é feita pelo navegador (não pelo `WavProjectExporter`), sem o compressor; o resultado pode diferir do motor. Limite de 10 minutos por arquivo nesta prévia.
- **Em breve:** IA, áudio espacial, masterização.

## Para integrar ao app instalado
Exige decisão separada: a tecnologia de UI ainda não foi escolhida (ADR-0001: JUCE depende de licença).
Se for um host com WebView, defina uma Content-Security-Policy restritiva e troque as funções de `30-preview-audio.js` e de abrir/salvar por chamadas à `AudioApplication`.

## Manutenção
- Se o esquema do projeto mudar no C++, atualize `js/10-project-model.js`.
- A lista da tela Motor (`ENGINE` em `js/60-views.js`) copia o `docs/STATUS.md`; atualize junto.
