# Deskonnect Desktop

Interface Tauri 2 em português para configurar sessões e descobrir computadores na rede. A página local usa HTML, CSS e JavaScript incorporados ao executável. O comando Rust de descoberta inicia o `deskonnect-core` da mesma instalação e lê o [contrato JSON v1](../docs/dev/discovery-v1.schema.json).

## Comandos npm na raiz

Com Node/npm, CMake, Qt, OpenSSL, Rust/Cargo e as dependências nativas instalados, execute na raiz do repositório:

```sh
npm run build
npm start
```

O build Release configura o CMake, compila o desktop Tauri e os auxiliares e instala a aplicação em `build/desktop/npm/`. No macOS, `npm start` abre a janela de `Deskonnect.app`. Para recompilar essa cópia, encerre-a antes. Os atalhos usam apenas os módulos padrão do Node e dispensam `npm install`.

Para gerar o pacote de distribuição da plataforma, execute `npm run package`. O CPack grava o resultado em `build/desktop/` (DMG no macOS). Os pré-requisitos de cada plataforma estão no [guia de build](../docs/dev/build.md).

## Compilar diretamente com CMake

A partir da raiz, com as dependências do [build nativo](../docs/dev/build.md), Rust/Cargo e os [pré-requisitos de desktop do Tauri](https://v2.tauri.app/start/prerequisites/) disponíveis:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TAURI_UI=ON
cmake --build build --config Release --target deskonnect-desktop --parallel
```

Inicie o executável `deskonnect-desktop` ao lado da biblioteca `deskonnect-session` e do `deskonnect-core`. Use o CMake para construir o desktop funcional. Em um bundle macOS, esse diretório é `Deskonnect.app/Contents/MacOS`. Em Windows, o serviço é instalado pelo instalador Deskonnect e a interface segue o modo de processo configurado.

Em Minha mesa, **Conectar a um servidor…** abre a busca e também permite informar um endereço manualmente. Por padrão, a busca escuta anúncios locais. A opção Incluir servidores salvos acrescenta a consulta aos destinos do perfil. Selecionar uma linha preenche endereço e porta. Conectar inicia a sessão com a política TLS do perfil. Os resultados da busca têm validade apenas para aquela consulta.

O launcher aceita `-h`, `--help`, `-v`, `--version` e `--reset`. O último limpa o diretório do perfil Deskonnect, incluindo as credenciais ali armazenadas. A ação **Restaurar perfil** na interface preserva as credenciais TLS.

## Controles

| Recurso | Entrada na interface |
| --- | --- |
| Descoberta, seleção de endereço manual ou anunciado, modo servidor/cliente e controle do processo | Minha mesa |
| Conexão atual, clientes conectados e saída do core | Minha mesa → Conexões e Atividade |
| Topologia, regras de troca, nomes/aliases, hotkeys, ações e clipboard | Minha mesa → Editar regras do servidor |
| Opções de entrada do cliente, rolagem e reconexão | Configuração → Entrada do cliente |
| Certificado, política TLS, interface e porta | Configuração → Rede e segurança |
| Idioma do controlador, comandos locais e serviço Windows | Configuração → Geral |
| Fingerprint local e confirmação de par desconhecido | Configuração → Rede e segurança e diálogo de confiança |
| Seleção do perfil interno ou arquivo externo | Configuração → Perfil e arquivos |
| Exportação de links e atalhos no formato .conf | Configuração → Perfil e arquivos |
| Diagnóstico e arquivo de log | Atividade → Diagnóstico… |
| Restaurar perfil, renomear e remover computadores | Configuração → Perfil e arquivos, com a sessão parada |
| Ajuda | Configuração → Ajuda |

Rede e TLS, regeneração de certificado, diagnóstico, idioma do controlador, prevenção de suspensão, comandos de entrada/saída e modo de serviço do Windows estão na webview. O editor de servidor em Tauri salva atalhos, ações, aliases, cantos, clipboard, protocolo e regras de troca no perfil interno. Em **Origem da configuração**, selecione um arquivo externo ou volte ao perfil interno. Enquanto o arquivo externo estiver ativo, o editor exibe o perfil interno salvo em modo de leitura. Uma edição concorrente exige recarregar o formulário. A consulta de identidade, os pedidos de confiança e admissão, a entrada do cliente, o aviso de serviço offline, a atividade e a ajuda contextual estão na webview. O Tauri carrega a biblioteca de sessão no próprio processo. Ela administra o perfil e o core, com um loop de eventos independente da janela. Abra uma interface Deskonnect por vez. Deskflow pode permanecer aberto e usa seu próprio perfil e core. O frontend e o controlador devem ser da mesma versão.

## Implementação e testes

- `web/` contém as telas. A lista de servidores usa texto simples para nomes anunciados e preserva o escopo dos endereços IPv6.
- `src-tauri/src/main.rs` expõe comandos locais para sessão, descoberta, atividade e ajuda. `discover` invoca a CLI e valida a resposta tipada. `control` envia ações enumeradas à biblioteca de sessão por uma interface C local.
- `native/DesktopSession.cpp` executa as ações e devolve eventos JSON por callback. A confirmação de certificados e a interação com o daemon usam os controles do Deskonnect.
- Para verificar o contrato Rust e a interação do usuário na webview, rode a partir da raiz:

```sh
cargo test --locked --manifest-path tauri-ui/src-tauri/Cargo.toml
npm ci --prefix tauri-ui
npm test --prefix tauri-ui
```

Os testes de DOM usam jsdom com o transporte Tauri simulado. As dependências npm são exclusivas dos testes, e a interface distribuída funciona sem Node.

No macOS, para verificar também o pacote instalado, configure com `BUILD_OSX_BUNDLE=ON`, `BUILD_INSTALLER=ON` e `BUILD_TAURI_UI=ON`. Depois da compilação, instale em um diretório local e execute o teste de inicialização. Ele valida a assinatura, abre a webview com um perfil temporário e confirma a primeira chamada ao controlador nativo.

```sh
cmake --install build --prefix "$PWD/build/local"
python3 tauri-ui/tests/macos_bundle_smoke.py build/local/Deskonnect.app
```

## Validação local de compatibilidade

Para testar o instalador npm a partir da raiz do repositório, execute `npm run test:installer`. O teste gera o pacote, instala-o em um projeto temporário e executa a verificação pós-instalação. Também simula a ausência de dependências antes da compilação e remove um executável da cópia temporária para confirmar o diagnóstico. Para testar um tarball específico que inclua o comando `verify`, defina `DESKONNECT_TEST_PACKAGE` com o caminho do arquivo antes de executar o teste. No Windows, esse cenário usa `--no-service`.

O GitHub Actions publica o pacote no npm. Execute os testes no ambiente da plataforma. Em Linux com Deskflow instalado, Xvfb, xauth, OpenSSL e as dependências do core, rode na raiz do repositório:

```sh
deskflow_core=$(command -v deskflow-core) || exit 1
cmake --preset core -DSKIP_BUILD_TESTS=ON -DDESKFLOW_INTEROP_CORE="$deskflow_core"
cmake --build build/core --parallel
xvfb-run -a ctest --test-dir build/core/src/unittests --output-on-failure --no-tests=error
```

O teste `DeskflowInteropTest` alterna cliente e servidor nos protocolos Barrier e Synergy, com e sem TLS. Para homologar Wayland, verifique teclado, mouse e clipboard entre duas máquinas em uma sessão Wayland. No Windows, instale o MSI em um ambiente de teste local, confirme o serviço Deskonnect em execução e verifique a parada e o reinício pelo gerenciador de serviços.

## Minha mesa

O servidor publica a disposição salva e os computadores conectados pela própria sessão. Com cliente e servidor Deskonnect atualizados, o cliente exibe esse mesmo mapa. Para mover uma tela, arraste-a até a borda livre de outra. O servidor pode fazer isso diretamente.

Para editar pelo cliente, habilite TLS com verificação de certificados dos clientes no servidor e estabeleça a confiança entre as máquinas. Escolha **Solicitar permissão para organizar telas** no cliente e **Permitir nesta conexão** no servidor. O pedido de permissão expira após 45 segundos. O servidor pode revogar o acesso a qualquer momento. Reconectar exige uma nova autorização, mesmo com o mesmo nome e certificado.

Com a permissão ativa, cada arraste atualiza as bordas no core em execução. O mapa muda após a confirmação do core, mantendo a sessão de teclado e mouse. Se duas pessoas moverem telas a partir da mesma revisão, quem recebeu a recusa pode repetir no mapa atualizado.

Com servidor Deskflow, o cliente identifica a conexão e a disposição continua sob controle do servidor. Clientes Deskflow continuam usando o compartilhamento tradicional com um servidor Deskonnect. Configurações externas devem ser editadas no arquivo de origem.

Em **ⓘ → Posição da tela**, escolha uma borda livre e acione **Mover tela** para reposicionar pelo teclado. A bandeja oferece **Mostrar** e **Sair**. Com a sessão parada, a preferência **Recolher à bandeja ao fechar** controla o fechamento da janela principal.

Cada monitor mostra o nome configurado e um ícone do sistema informado pela máquina. Abra **ⓘ** para consultar hostname, usuário compartilhado e duração da sessão quando disponíveis. Em **Configuração**, cada pessoa pode habilitar ou desabilitar **Compartilhar meu nome de usuário no mapa**. Essa opção começa desativada. Pares que não informam o sistema recebem um ícone genérico.

Ao arrastar, a silhueta translúcida marca o encaixe válido mais próximo do ponteiro, inclusive no espaço vazio da mesa. Ao soltar, ela permanece até a confirmação ou recusa. As animações respeitam a preferência de movimento reduzido do sistema.

Na lista de servidores, na sessão e nos monitores, **DF** identifica Deskflow, **S** identifica Synergy e **DK** identifica Deskonnect. O ícone usa a marca declarada no anúncio ou no canal de layout, ou os campos reconhecidos de um certificado TLS já aceito. Esses dados servem apenas para exibição. Uma conexão sem identificação suficiente mostra **?**, inclusive quando usa o protocolo Synergy.

## Navegação entre computadores

Em **Preferências → Editor do servidor → Atalhos**, o perfil interno permite alterar três combinações. As regras de perfis antigos continuam salvas. Uma conexão com servidor Deskflow ou Synergy segue os atalhos configurados naquele servidor.

| Ação no servidor Deskonnect | Padrão | Comportamento |
| --- | --- | --- |
| Próxima tela | Ctrl+Alt+→ | Percorre os computadores conectados na ordem da mesa, linha por linha, e volta ao primeiro. Sem mapa visual, usa a ordem dos nomes. |
| Travar ou liberar bordas | Ctrl+Alt+↑ | Impede a travessia pelo mouse. A trava acompanha a troca por teclado até ser desligada. |
| Escolher tela | Ctrl+Meta | Segure para abrir. Use as setas e solte para confirmar, ou Esc para cancelar. A combinação com um número de 1 a 9 escolhe o computador diretamente. |

Meta corresponde a Command no Mac e a Windows ou Super nos outros teclados. O servidor atribui o número na primeira conexão e o reserva para reconexões. A mesa mostra esse número e destaca o computador em foco.

A janela do seletor ocupa o monitor que contém o ponteiro no computador controlado. O Deskonnect informa ao servidor nome, posição, dimensões e escala do monitor quando o sistema disponibiliza esses dados. Clientes Deskflow e Synergy podem participar das trocas por teclado. A exibição remota do seletor requer a interface Deskonnect no computador controlado. Em Wayland com múltiplos monitores, a janela fica oculta quando o compositor não fornece a posição global. A sobreposição em jogos com fullscreen exclusivo depende da plataforma e requer homologação local.

No Linux/X11, com as dependências do teste de compatibilidade e `xdotool`, o comando abaixo exercita a navegação usando o core recém-compilado, um cliente Deskflow e displays Xvfb isolados. Também verifica o anúncio de um monitor e a abertura e o fechamento do seletor remoto entre dois cores Deskonnect.

```sh
python3 src/unittests/net/deskflow_interop_test.py build/core/bin/deskonnect-core "$(command -v deskflow-core)" --navigation
```


No macOS, o teste abaixo abre uma cópia temporária do desktop com o controlador simulado. Ele mede a janela real com Core Graphics, compara seus limites aos do monitor sob o ponteiro e verifica que o aplicativo ativo é preservado. Execute em uma sessão gráfica local.

```sh
python3 tauri-ui/tests/macos_selector_smoke.py build/desktop/bin/deskonnect-desktop
```

### Avisos sobre a tela

Ao travar ou liberar as bordas, uma cápsula escura com o ícone do Deskonnect exibe o estado no alto do monitor sob o ponteiro. O quick switch reutiliza essa cápsula no destino para mostrar o número e o nome do computador. Ao atravessar com o mouse, duas ondulações transparentes marcam a passagem. A primeira se contrai no ponto de saída e a segunda se abre no ponto de entrada. Cada computador desenha sua fase localmente a partir das coordenadas da travessia. Para ver as duas fases, use esta versão do Deskonnect nas duas máquinas.

Os avisos usam uma janela transparente que ignora cliques e não solicita foco. A preferência do sistema por movimento reduzido mantém a mensagem de trava estática e suprime a onda de travessia. A exibição remota depende de o cliente Deskonnect anunciar suporte a avisos. Aplicam-se os mesmos limites de posicionamento e fullscreen do seletor. O build para macOS habilita a opção de transparência de webviews do Tauri (`macos-private-api`).

## Compartilhar as entradas de um cliente

Em **Minha mesa**, passe o ponteiro sobre o card ou alcance seus controles com Tab. No próprio card do cliente, as bolhas de **Mouse** e **Teclado** permitem oferecer ou retirar cada dispositivo. Com TLS e certificados de cliente verificados, o servidor mostra um escudo no card desse cliente para aprovar a oferta. A aprovação vale até a desconexão ou revogação. Alterar os dispositivos durante a conexão preserva a aprovação.

No card de um cliente aprovado, o servidor pode pausar ou retomar cada dispositivo oferecido. No próprio card, o servidor controla o envio das suas entradas para as outras telas. Uma pausa libera teclas ou botões mantidos pela origem correspondente. Os ícones indicam quais entradas estão habilitadas para transmitir. A conexão convencional com servidores Deskflow e Synergy continua recebendo teclado e mouse sem exigir uma oferta. O foco da mesa continua sendo único. A pausa controla a transmissão e a captura local segue as regras de foco da plataforma.


A captura usa o event tap no macOS (requer Acessibilidade), os hooks no Windows e os dispositivos físicos do XInput2 no X11.

No Linux/Wayland, o cliente disponibiliza a oferta quando o portal `InputCapture` anuncia suporte a teclado e ponteiro. Depois da aprovação no servidor, aceite também o pedido do compositor no cliente. Com outra máquina em foco, leve o ponteiro do cliente a uma borda externa para ativar a captura. A partir daí o servidor encaminha movimentos, cliques, rolagem e teclas para a tela ativa.

Quando o foco volta ao cliente Wayland, a captura termina e os dispositivos voltam a atuar localmente. Ao mudar o foco para outra máquina pelo servidor, o compositor pode pedir consentimento novamente. A sessão `RemoteDesktop` continua responsável pelas entradas que o cliente recebe. Para aprovar ofertas, use um servidor Deskonnect com backend macOS, Windows ou X11. Um servidor Deskflow convencional continua podendo controlar esse cliente.


Para executar o teste local em Linux/X11, instale Xvfb, Xauth, Xinput, Xdotool e OpenSSL, e execute na raiz do projeto:

```sh
python3 src/unittests/net/deskflow_interop_test.py build/desktop/bin/deskonnect-core /usr/bin/deskflow-core --shared-input
```

O teste cria displays virtuais e certificados temporários, aprova a oferta, movimenta o cursor e mantém teclas e botões pressionados para verificar a revogação e a desconexão.

Para testar o cliente Wayland em Linux, configure o build com os testes nativos habilitados. O teste usa libeis, um portal D-Bus simulado e um servidor X11 em Xvfb. Instale também os pacotes de desenvolvimento de libeis, `dbus-run-session` e os módulos Python `dbus` e `gi` antes de configurar o CMake. Execute no diretório do projeto, ajustando o caminho do build local:

```sh
ctest --test-dir build/desktop/src/unittests -R '^WaylandSharedInputTest$' --no-tests=error --output-on-failure
```

No Linux/X11, configure `DESKFLOW_INTEROP_CORE` com o caminho do `deskflow-core` e `SYNERGY_INTEROP_SERVER` com o caminho do servidor Synergy (`synergys` ou `synergy-core`). Os testes `DeskflowReceiveInputTest` e `SynergyReceiveInputTest` iniciam cada servidor e o cliente Deskonnect em displays virtuais separados e verificam tecla e botão pressionados e soltos no destino. O protocolo mínimo aceito pelo cliente é 1.6.
