# Deskonnect Desktop

Interface Tauri 2 em português para configurar sessões e descobrir computadores na rede. A página local usa HTML, CSS e JavaScript incorporados ao executável. O comando Rust de descoberta inicia o `deskonnect-core` da mesma instalação e lê o [contrato JSON v1](../docs/dev/discovery-v1.schema.json).

## Comandos npm na raiz

Com Node/npm, CMake, Qt, OpenSSL, Rust/Cargo e as dependências nativas instalados, execute na raiz do repositório:

```sh
npm run build
npm start
```

O build Release configura o CMake, compila o desktop Tauri e os auxiliares e instala a aplicação em `build/desktop/npm/`. No macOS, `npm start` abre `Deskonnect.app` pela bandeja. Para recompilar essa cópia, encerre-a antes. Os atalhos usam apenas os módulos padrão do Node e dispensam `npm install`.

Para gerar o pacote de distribuição da plataforma, execute `npm run package`. O CPack grava o resultado em `build/desktop/` (DMG no macOS). Os pré-requisitos de cada plataforma estão no [guia de build](../docs/dev/build.md).

## Compilar diretamente com CMake

A partir da raiz, com as dependências do [build nativo](../docs/dev/build.md), Rust/Cargo e os [pré-requisitos de desktop do Tauri](https://v2.tauri.app/start/prerequisites/) disponíveis:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TAURI_UI=ON
cmake --build build --config Release --target deskonnect-desktop --parallel
```

Inicie o executável `deskonnect-desktop` gerado ao lado dos executáveis Qt e core. Se usar o build via Cargo isoladamente, defina `DESKONNECT_BIN_DIR` como o diretório absoluto que contém os **dois executáveis compilados a partir deste checkout**. Em um bundle macOS, esse diretório é `Deskonnect.app/Contents/MacOS`. Em Windows, o serviço é instalado pelo instalador Deskonnect e a interface segue o modo de processo configurado.

Por padrão, Buscar servidores escuta anúncios locais. A opção Incluir servidores salvos acrescenta a consulta aos destinos do perfil. Selecionar uma linha preenche endereço e porta. Conectar inicia a sessão com a política TLS do perfil. Os resultados da busca têm validade apenas para aquela consulta.

## Controles

| Recurso | Entrada na interface |
| --- | --- |
| Descoberta, seleção de endereço manual ou anunciado, modo servidor/cliente e controle do processo | Sessão |
| Conexão atual, clientes conectados e saída do core | Sessão e Atividade |
| Topologia, regras de troca, nomes/aliases, hotkeys, ações e clipboard | Configuração → Configurar servidor |
| Opções de entrada do cliente, rolagem e reconexão | Configuração → Configurar cliente |
| Certificado, política TLS, plataforma, serviço Windows e logs | Configuração → Editar preferências |
| Fingerprint local e confirmação de par desconhecido | Configuração → Ver fingerprint, e diálogo de confiança durante a conexão |
| Exportação da configuração, ajuda e demais ações tradicionais | Configuração → Abrir controles ou Abrir ajuda |
| Bandeja | O controlador nativo encaminha restaurar, minimizar e sair à janela Tauri |

As ações avançadas abrem os diálogos Qt existentes. O controlador pertence à janela Tauri e usa a mesma instância de `MainWindow` e `CoreProcess` para editar o perfil e controlar o processo. Abra uma interface Deskonnect por vez. Deskflow pode permanecer aberto e usa seu próprio perfil e core. O frontend e o controlador devem ser da mesma versão.

## Implementação e testes

- `web/` contém as telas. A lista de servidores usa texto simples para nomes anunciados e preserva o escopo dos endereços IPv6.
- `src-tauri/src/main.rs` expõe dois comandos locais. `discover` invoca a CLI e valida a resposta tipada. `control` envia ações enumeradas à ponte Qt pelos pipes do processo filho.
- `native/TauriBridge.cpp` executa as ações no loop Qt e devolve eventos JSON por linha. A confirmação de certificados e a interação com o daemon usam os controles do Deskonnect.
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

O Deskonnect inicia pela bandeja. Clique no ícone dos monitores para abrir o painel. Fechar o painel ou escolher **Sair do Deskonnect** desconecta a sessão e encerra o aplicativo. O ícone indica conexão ou reconexão com um arco animado, conexão estabelecida com um visto, erro com um X, desconexão com um traço e servidor à espera com um círculo. Em um ambiente sem bandeja, o painel abre como janela. Em Configuração, **Sair do Deskonnect** encerra o aplicativo. Na aba Sessão, **Inserir endereço** permite conexão manual durante a descoberta e **Alterar porta** ajusta a porta TCP. Anúncios com produto reconhecido mostram a marca declarada. Servidores legados aparecem como **Servidor compatível**.
