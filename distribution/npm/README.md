# Deskonnect pelo npm

Com Node.js 22 ou superior, instale a CLI e execute o comando de instalação na pasta onde deseja o aplicativo:

```sh
npm i @noctacore/deskonnect
npx deskonnect install
```

O primeiro comando instala a CLI no projeto. A preparação das ferramentas e o build nativo começam com `npx deskonnect install`. Em um terminal de pelo menos 40 colunas e 22 linhas, o instalador abre um painel único com as cinco etapas, o tempo da etapa atual e as últimas linhas da compilação. Ctrl+C cancela e restaura o terminal. Em CI ou terminais menores, cada etapa aparece em uma linha. Em caso de falha, o resumo indica a etapa e o diagnóstico. A saída usa texto simples em logs redirecionados e aceita `NO_COLOR` para desativar as cores no terminal. O comando cria `Deskonnect.app` no macOS e `Deskonnect/` no Linux e Windows, na pasta atual. O registro oculto `.deskonnect-npm-install.json` permite substituir uma instalação anterior. Encerre o aplicativo antes de repetir `npx deskonnect install` para reinstalar ou atualizar a cópia local.

O fonte acompanha o pacote. A instalação seleciona um manifesto por sistema e arquitetura (x64 ou arm64), usa CMake, Ninja e Rust/Cargo locais compatíveis e obtém os componentes portáteis faltantes das distribuições oficiais, com verificação SHA-256 antes da extração. CMake e Ninja ausentes são baixados em paralelo. Após a validação dos SDKs locais, os três componentes portáteis de Rust também são baixados em paralelo quando necessários. O painel mostra o progresso de cada arquivo e os MiB recebidos quando o servidor não informa o tamanho. O build usa o preset `desktop` do CMake com Ninja. Os fontes, ferramentas baixadas e intermediários ficam no temporário do sistema até o final da instalação. O Cargo também pode usar seu cache habitual para as dependências do Cargo.lock.

O SDK Qt 6.7+ (Core, Widgets, Network, LinguistTools), OpenSSL 3 de desenvolvimento e um compilador C++20 devem estar disponíveis para a arquitetura local. Para SDKs fora dos caminhos padrão, exporte CMAKE_PREFIX_PATH e OPENSSL_ROOT_DIR. No macOS são necessários o SDK/Clang das Command Line Tools e macdeployqt. No Windows, execute o comando em um PowerShell comum. O instalador aproveita um ambiente MSVC ativo ou localiza o Visual Studio/Build Tools com vswhere e carrega VsDevCmd para a arquitetura do Node. Se necessário, abra o [Visual Studio Installer](https://visualstudio.microsoft.com/visual-cpp-build-tools/), selecione “Desenvolvimento para desktop com C++”, as ferramentas MSVC para sua arquitetura e o Windows SDK em “Componentes individuais”. O [Windows SDK](https://developer.microsoft.com/en-us/windows/downloads/windows-sdk/) também tem instalador próprio. O build ainda requer windeployqt e tar do Windows. No Linux com glibc são necessários Qt DBus, GTK 3, WebKitGTK 4.1, X11, libei, libportal, xkbcommon e os respectivos pacotes de desenvolvimento. O instalador informa os requisitos ausentes. A configuração do projeto verifica o SDK e as bibliotecas antes de compilar.

## Preparar os Build Tools no Windows

Se faltarem o MSVC ou o Windows SDK, instale a CLI e execute no PowerShell:

```powershell
npx deskonnect prepare-windows
```

O comando usa a arquitetura do Node (x64 ou ARM64). Se já houver um ambiente compatível, ele termina sem instalar nada. Se encontrar uma instalação do Visual Studio, adiciona os componentes C++ e o Windows SDK à instância localizada pelo `vswhere`. Em uma máquina sem Visual Studio, usa o WinGet para instalar o Visual Studio 2022 Build Tools e aceitar os termos do pacote e da fonte. O Windows pode pedir elevação. Se houver solicitação de reinicialização, reinicie e execute o comando novamente.

A preparação mostra a detecção, a instalação e a validação no painel do terminal. Depois de preparar o MSVC e o Windows SDK, o build requer o kit Qt 6.7+ para MSVC (Core, Widgets, Network, LinguistTools e windeployqt), OpenSSL 3 de desenvolvimento da mesma arquitetura e tar. Se já instalou os kits fora dos caminhos padrão, ajuste este exemplo para as pastas reais no PowerShell:

```powershell
$env:CMAKE_PREFIX_PATH = 'C:\Qt\6.9.3\msvc2022_64'
$env:Path = "$env:CMAKE_PREFIX_PATH\bin;$env:Path"
$env:OPENSSL_ROOT_DIR = 'C:\Program Files\OpenSSL-Win64'
npx deskonnect install
```

Para remover a instalação independente dos Build Tools 2022, execute `npx deskonnect prepare-windows --uninstall`. Isso afeta outros projetos que usam essas ferramentas. A CLI procura o pacote exato pelo ID do WinGet e, quando o ID não corresponde ao registro local, tenta o nome exato da instalação. Para reinstalar, execute `npx deskonnect prepare-windows`.

## Preparar a distribuição

A partir da raiz, execute `node distribution/npm/pack.mjs`. O comando empacota a CLI de `cli/` e os fontes do aplicativo em `noctacore-deskonnect-0.1.0.tgz`. Em uma pasta separada, teste com `npm i /caminho/noctacore-deskonnect-0.1.0.tgz` e `npx deskonnect install`. Publique **o .tgz gerado** quando estiver pronto. O package.json da raiz continua privado. Para executar os testes da CLI e da distribuição, use `node --test cli/tests/*.test.mjs distribution/npm/tests/*.test.mjs`.

Para validar os downloads oficiais no macOS, execute `DESKONNECT_TEST_DOWNLOADS=1 node --test cli/tests/installer.test.mjs`. Para testar uma instalação real, com o SDK nativo preparado, execute `DESKONNECT_TEST_BUILD=1 node --test distribution/npm/tests/npm-install.test.mjs`. No Windows, defina essas variáveis no terminal e informe em `npm_execpath` o caminho de `npm-cli.js` para o teste de integração.

Se houver uma interrupção abrupta durante a cópia final, a pasta `.deskonnect-install.lock` no destino pode conter a cópia anterior em `previous`. Antes de repetir a instalação, confirme que nenhum instalador está rodando, recupere essa cópia se necessário e remova a pasta de bloqueio.

## Primeira publicação

1. Envie para a branch `main` do fork o commit que contém o aplicativo, o instalador, o lockfile das ferramentas de release e o workflow `.github/workflows/npm-release.yml`. Use um checkout limpo desse commit para preparar a primeira versão. O campo `repository.url` do pacote deve corresponder ao repositório no GitHub.
2. Com uma conta npm de e-mail verificado e 2FA habilitado, execute na raiz:

   ```sh
   npm login --registry=https://registry.npmjs.org/
   npm whoami --registry=https://registry.npmjs.org/
   node distribution/npm/pack.mjs
   npm publish ./noctacore-deskonnect-0.1.0.tgz --dry-run --access public
   npm publish ./noctacore-deskonnect-0.1.0.tgz --access public
   npm view @noctacore/deskonnect@latest version --registry=https://registry.npmjs.org/
   ```

3. Depois de confirmar a versão `0.1.0` no registro, marque o **mesmo commit usado para gerar o pacote** com `git tag deskonnect-v0.1.0` e envie a tag com `git push origin deskonnect-v0.1.0`.
4. Em npmjs.com, abra **@noctacore/deskonnect → Settings → Trusted Publisher → GitHub Actions**. Informe usuário **augustos0204**, repositório **deskonnect**, workflow **npm-release.yml**, deixe o ambiente em branco e habilite **npm publish**. Configure o vínculo quando a próxima versão estiver pronta. O npm exige a primeira publicação pelo vínculo em até dois dias.

## Próximas versões

Cada push na `main` dispara o workflow, inclusive merges. Enquanto faltar a tag inicial `deskonnect-v0.1.0`, ele informa que aguarda a primeira publicação. Após o bootstrap, o semantic-release decide se há uma versão a publicar. Para reexecutar a análise manualmente, use **GitHub → Actions → Publicar Deskonnect no npm → Run workflow** na `main`. O GitHub precisa permitir a criação das tags `deskonnect-v*` pelo workflow. O job usa OIDC para publicar e o GITHUB_TOKEN automático para enviar a tag. As dependências do semantic-release ficam em `distribution/release`.

O semantic-release avalia os commits desde a última tag do Deskonnect. `fix: corrige reconexão` gera patch, `feat: adiciona pareamento` gera minor e um rodapé `BREAKING CHANGE: descrição` gera major. Se houver mais de um tipo, vale o maior incremento. Commits exclusivamente de documentação com `docs:` normalmente encerram a execução sem publicação. A versão calculada é aplicada ao pacote preparado em `dist/npm-release`. As versões do aplicativo nativo e do projeto Tauri seguem o build existente.

Depois da publicação, qualquer pessoa com os pré-requisitos da plataforma pode executar `npm i @noctacore/deskonnect` e então `npx deskonnect install`.

Consulte a [configuração oficial de Trusted Publishers do npm](https://docs.npmjs.com/trusted-publishers/) e a [integração do semantic-release com GitHub Actions](https://semantic-release.org/recipes/ci-configurations/github-actions/).
