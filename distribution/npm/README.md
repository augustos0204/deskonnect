# Deskonnect pelo npm

Com Node.js 22 ou superior, instale a CLI e execute o comando de instalação na pasta onde deseja o aplicativo:

```sh
npm i @noctacore/deskonnect
# No Windows, prepare os SDKs antes da primeira instalação:
# npx deskonnect prepare-windows
npx deskonnect install
```

O primeiro comando instala a CLI no projeto. A preparação das ferramentas e o build nativo começam com `npx deskonnect install`. Com entrada e saída interativas e pelo menos 40 colunas e 22 linhas, `install`, `prepare-windows` e `uninstall` abrem o painel Terminal Kit. O título Etapas mostra o tempo total em segundos. Cada etapa tem sua própria duração e as pendentes aparecem com um travessão. Clique em uma etapa ou navegue com Tab, Shift+Tab e as setas. L, Enter ou um clique em Ver logs abre o histórico da etapa. Use a roda ou as setas para rolar e Esc para voltar à etapa atual. Ctrl+C cancela e restaura o terminal. Em CI ou terminais menores, cada etapa aparece em uma linha. Em caso de falha, o resumo indica a etapa e o diagnóstico. A saída usa texto simples em logs redirecionados e aceita `NO_COLOR` para desativar as cores no terminal. O comando cria `Deskonnect.app` no macOS e `Deskonnect/` no Linux e Windows, na pasta atual. O registro oculto `.deskonnect-npm-install.json` permite substituir uma instalação anterior. Encerre o aplicativo antes de repetir `npx deskonnect install` para reinstalar ou atualizar a cópia local.

O fonte acompanha o pacote. A instalação seleciona um manifesto por sistema e arquitetura (x64 ou arm64), usa CMake, Ninja e Rust/Cargo locais compatíveis e obtém os componentes portáteis faltantes das distribuições oficiais, com verificação SHA-256 antes da extração. CMake e Ninja ausentes são baixados em paralelo. Após a validação dos SDKs locais, os três componentes portáteis de Rust também são baixados em paralelo quando necessários. O painel mostra o progresso de cada arquivo e os MiB recebidos quando o servidor não informa o tamanho. O build usa o preset `desktop` do CMake com Ninja. Os fontes, ferramentas baixadas e intermediários ficam no temporário do sistema até o final da instalação. O Cargo também pode usar seu cache habitual para as dependências do Cargo.lock.

O SDK Qt 6.7+ (Core, Network, LinguistTools), OpenSSL 3 de desenvolvimento e um compilador C++20 devem estar disponíveis para a arquitetura local. Para SDKs fora dos caminhos padrão, exporte CMAKE_PREFIX_PATH e OPENSSL_ROOT_DIR. No macOS são necessários o SDK/Clang das Command Line Tools e macdeployqt. No Windows, execute o comando em um PowerShell comum. O instalador aproveita um ambiente MSVC ativo ou localiza o Visual Studio/Build Tools com vswhere e carrega VsDevCmd para a arquitetura do Node. Se necessário, abra o [Visual Studio Installer](https://visualstudio.microsoft.com/visual-cpp-build-tools/), selecione “Desenvolvimento para desktop com C++”, as ferramentas MSVC para sua arquitetura e o Windows SDK em “Componentes individuais”. O [Windows SDK](https://developer.microsoft.com/en-us/windows/downloads/windows-sdk/) também tem instalador próprio. O build ainda requer windeployqt e tar do Windows. No Linux com glibc são necessários Qt DBus, GTK 3, WebKitGTK 4.1, X11, libei, libportal, xkbcommon e os respectivos pacotes de desenvolvimento. O instalador informa os requisitos ausentes. A configuração do projeto verifica o SDK e as bibliotecas antes de compilar.

No Windows, abra `Deskonnect\deskonnect.exe` após a instalação. A janela Tauri abre em **Minha mesa**. Também é possível iniciar a interface diretamente com `Deskonnect\deskonnect-desktop.exe`.

## Preparar o Windows

Na pasta de destino, execute em um PowerShell comum:

```powershell
npm install @noctacore/deskonnect
npx deskonnect prepare-windows
npx deskonnect install
```

A preparação detecta ou instala o MSVC e o Windows SDK e verifica os kits com o CMake. Antes de baixar, verifica o ambiente, kits MSVC da pasta Qt na unidade do sistema, QTDIR, pastas bin do PATH e instalações vcpkg em VCPKG_ROOT ou no perfil do usuário. O CMake testa os componentes e a vinculação para a arquitetura do Node. Se faltar o Qt, usa o WinGet para obter o aqtinstall e baixa o Qt 6.9.3 para MSVC da arquitetura do Node. Para OpenSSL, seleciona uma versão 3.x do pacote de desenvolvimento ShiningLight.OpenSSL.Dev. O Windows pode pedir elevação ou reinicialização. Após reiniciar, repita a preparação.

Os caminhos validados são registrados em `%LOCALAPPDATA%\Deskonnect\sdk\<arquitetura>\kits.json`. O comando install reutiliza esses caminhos inclusive em um novo PowerShell. Para kits personalizados, defina CMAKE_PREFIX_PATH e OPENSSL_ROOT_DIR antes da primeira preparação. O tar do Windows também deve estar disponível.

Para remover a instalação independente dos Build Tools 2022, execute `npx deskonnect prepare-windows --uninstall`. Isso afeta outros projetos que usam essas ferramentas. A CLI procura o pacote exato pelo ID do WinGet e, quando o ID não corresponde ao registro local, tenta o nome exato da instalação. Para reinstalar, execute `npx deskonnect prepare-windows`.

## Desinstalar

Execute `npx deskonnect uninstall` na pasta em que rodou `npx deskonnect install`. O comando verifica o recibo da CLI e remove a pasta de executáveis `Deskonnect` (ou `Deskonnect.app` no macOS). Antes da remoção, a CLI verifica o caminho dos processos e encerra os executáveis desta instalação. Outras cópias podem continuar abertas. No Windows, o serviço em Program Files e sua regra de firewall são compartilhados. Para removê-los, execute explicitamente `npx deskonnect uninstall --service`. A opção `--no-service` continua disponível. As configurações pessoais, os SDKs e o pacote npm são preservados.

## Instalar o serviço do Windows

Feche o Deskonnect e execute `npx deskonnect install`. Após entregar o aplicativo, a CLI pede elevação pelo UAC para a etapa do serviço. O Windows PowerShell copia o daemon, o core e suas DLLs do build validado para `%ProgramFiles%\Deskonnect CLI Service\app`, registra o serviço Deskonnect com início automático e confirma que está em execução. A CLI também registra uma regra de entrada TCP para o executável protegido do core, limitada à sub-rede local nos perfis Privado e Público. Reinstalar atualiza a regra existente da CLI. A remoção do serviço exclui essa regra. A TUI acompanha a operação. O instalador npm usa as ferramentas nativas do Windows e dispensa WiX e o SDK .NET.

Para usar apenas o aplicativo na sessão do usuário, execute `npx deskonnect install --no-service`. Para remover o serviço e sua cópia protegida dos binários, execute `npx deskonnect uninstall --service`. A CLI verifica a marca de propriedade e o caminho registrado antes de atualizar ou remover. Se o serviço pertencer a um MSI anterior, desinstale esse pacote em **Aplicativos instalados** antes de migrar. O aplicativo local e os SDKs são independentes da remoção do serviço.

Se a elevação for cancelada, o aplicativo já entregue continua disponível. Use `Get-Service Deskonnect` para verificar o estado. Se você selecionou Disable no aviso de serviço offline, reative o modo de serviço nas configurações da interface.

## Preparar a distribuição

A partir da raiz, execute `node distribution/npm/pack.mjs`. O comando empacota a CLI de `cli/` e os fontes do aplicativo em `noctacore-deskonnect-0.1.0.tgz`. Em uma pasta separada, teste com `npm i /caminho/noctacore-deskonnect-0.1.0.tgz` e `npx deskonnect install`. Publique **o .tgz gerado** quando estiver pronto. O package.json da raiz continua privado. Para executar os testes da CLI e da distribuição, instale as dependências de desenvolvimento com `npm ci --prefix cli` e use `node --test cli/tests/*.test.mjs distribution/npm/tests/*.test.mjs`.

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

A `main` publica versões estáveis em `latest`. A `develop` publica pré-versões `-beta.N` em `beta`. Cada push nessas branches dispara o workflow, inclusive merges. Enquanto faltar a tag inicial `deskonnect-v0.1.0`, ele informa que aguarda a primeira publicação. Após o bootstrap, o semantic-release decide se há uma versão a publicar. Para reexecutar a análise manualmente, use **GitHub → Actions → Publicar Deskonnect no npm → Run workflow** na branch desejada. O GitHub precisa permitir a criação das tags `deskonnect-v*` pelo workflow. O job usa OIDC para publicar e o GITHUB_TOKEN automático para enviar a tag. As dependências do semantic-release ficam em `distribution/release`.

O semantic-release avalia os commits desde a última tag do Deskonnect. `fix: corrige reconexão` gera patch, `feat: adiciona pareamento` gera minor e um rodapé `BREAKING CHANGE: descrição` gera major. Se houver mais de um tipo, vale o maior incremento. Commits exclusivamente de documentação com `docs:` normalmente encerram a execução sem publicação. A versão calculada é aplicada ao pacote preparado em `dist/npm-release`. As versões do aplicativo nativo e do projeto Tauri seguem o build existente.

Para testar a pré-versão no Windows, use uma pasta de teste e execute `npm view @noctacore/deskonnect dist-tags`. Com a tag `beta` disponível, use `npx @noctacore/deskonnect@beta prepare-windows` para preparar os SDKs na primeira instalação e `npx @noctacore/deskonnect@beta install` para instalar.

Depois da publicação, qualquer pessoa com os pré-requisitos da plataforma pode executar `npm i @noctacore/deskonnect` e então `npx deskonnect install`.

Consulte a [configuração oficial de Trusted Publishers do npm](https://docs.npmjs.com/trusted-publishers/) e a [integração do semantic-release com GitHub Actions](https://semantic-release.org/recipes/ci-configurations/github-actions/).

## Verificação após a instalação

Na pasta em que você executou `npx deskonnect install`, rode `npx --offline deskonnect verify`. A CLI verifica os arquivos do desktop e da biblioteca de sessão, executa o launcher e o core com `--version` e, no macOS, verifica a assinatura do bundle. O comando pode ser repetido com uma sessão em andamento. Uma falha retorna código diferente de zero e identifica o arquivo ou o comando que falhou.

## Áudio virtual opcional

Na etapa de áudio do painel de instalação, `npx deskonnect install` pergunta se você quer preparar o microfone e o alto-falante virtuais. Responda `s` para preparar os componentes ou pressione Enter para concluir só a instalação do aplicativo. Em CI ou com entrada ou saída de diagnóstico redirecionada, a pergunta é omitida. Use `--audio` para selecionar o setup diretamente. O comando instala o pacote HAL no macOS, verifica PipeWire no Linux e solicita a instalação do driver no Windows quando o pacote assinado está disponível. O instalador verifica primeiro se o driver já está ativo e procura o pacote junto ao aplicativo. Quando há uma versão cadastrada para a arquitetura, baixa os arquivos por HTTPS e verifica cada SHA-256 antes de solicitar elevação ao Windows. No Linux, a instalação de dependências usa APT, DNF ou Pacman e deve ser iniciada na sessão do usuário. No Windows, builds locais podem receber a pasta do pacote assinado por `DESKONNECT_WINDOWS_AUDIO_PACKAGE_DIR`. A ativação de cada rota continua no card da máquina.
