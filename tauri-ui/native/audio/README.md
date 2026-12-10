# Áudio sob demanda

No card local, escolha o microfone físico a oferecer. Para reproduzir no servidor, escolha **Alto-falante → Enviar o som para o servidor** no cliente e aprove o pedido no servidor. Depois da aprovação, escolha **Deskonnect Speaker** como saída nos ajustes de som do emissor ou no aplicativo que deseja transmitir. A reprodução acompanha a saída padrão do sistema de destino. Para oferecer o alto-falante de outro cliente, selecione **Ouvir neste computador** nele. No cliente também é possível escolher um dispositivo oferecido pelo servidor ou por outro cliente. No servidor, o botão correspondente no card do cliente permite aprovar ou revogar a rota. O seletor começa em **Desligado**. Uma rota de microfone leva a captura física até a entrada virtual do destinatário. Uma rota de alto-falante leva a reprodução do aplicativo até a saída física de quem a ofereceu.

O áudio exige uma conexão Deskonnect autenticada entre os participantes. Cada rota abre uma conexão TLS ao servidor. Duas versões com suporte a SRTP negociam nesse canal uma chave efêmera e portas UDP para a mídia. O emissor começa em TLS, testa UDP e usa SRTP após confirmação de recebimento. Se a confirmação expirar por 250 ms de transmissão, o áudio volta ao TLS e os testes de UDP continuam na mesma sessão. Versões anteriores usam o protocolo PCM/TLS original. A política de firewall local precisa permitir conexões ao aplicativo desktop do servidor a partir dos clientes desejados. O núcleo mantém teclado e mouse no canal habitual. O áudio usa PCM de 16 bits a 48 kHz, mono para microfone e estéreo para reprodução, sem ajuste de ganho adicional. Cada participante pode usar uma fonte por tipo no próprio seletor. O servidor pode intermediar pares distintos e revogar cada rota.

Quando as duas pontas oferecem recuperação seletiva, o receptor pode solicitar pelo canal TLS um bloco recente que faltou na sequência UDP. O emissor mantém quatro blocos recentes e limita o reparo a um envio extra por 25 ms. A janela de reordenação continua em 10 ms. Em Activity, `repairBlocksSent` conta os reenvios, `repairBlocksRecovered` registra as recuperações no receptor e `peerNetworkLostBlocks` mostra no emissor a última contagem de lacunas confirmadas pelo receptor.

Na saída física do macOS e do Windows, uma falta de amostras aumenta a reserva para a próxima retomada em 5 ms, de 15 até 25 ms. A cada 30 segundos de reprodução contínua, a reserva alvo diminui 5 ms até voltar a 15 ms. O receptor registra o alvo em `playoutTargetMs` e as amostras ausentes em `missingFrames`.

Se apenas o canal de áudio cair, o servidor preserva a aprovação e tenta reconectar automaticamente com uma nova credencial. O intervalo entre falhas consecutivas cresce de meio segundo até oito segundos. O card continua permitindo revogar durante a espera. Revogar, retirar a oferta, trocar a solicitação ou encerrar a conexão principal invalida essa aprovação.

## Instalação

Na etapa de áudio do painel de instalação, `npx deskonnect install` pergunta se você quer preparar o microfone e o alto-falante virtuais. Responda `s` para preparar os componentes ou pressione Enter para concluir só a instalação do aplicativo. Em CI ou com entrada ou saída de diagnóstico redirecionada, a pergunta é omitida. Use `--audio` para selecionar o setup diretamente. O comando instala o pacote HAL no macOS, verifica PipeWire no Linux e solicita a instalação do driver no Windows quando o pacote assinado está disponível. O instalador verifica primeiro se o driver já está ativo e procura o pacote junto ao aplicativo. Quando há uma versão cadastrada para a arquitetura, baixa os arquivos por HTTPS e verifica cada SHA-256 antes de solicitar elevação ao Windows. No Linux, a instalação de dependências usa APT, DNF ou Pacman e deve ser iniciada na sessão do usuário. No Windows, builds locais podem receber a pasta do pacote assinado por `DESKONNECT_WINDOWS_AUDIO_PACKAGE_DIR`. A ativação de cada rota continua no card da máquina.

- **Linux** requer uma sessão PipeWire com gerenciador de sessão e as ferramentas `pw-cat` e `pw-dump`. O helper acompanha o desktop. Os nós virtuais existem enquanto o processo da rota está ativo.
- **macOS** inclui o instalador opcional `DeskonnectAudio.pkg` em `Deskonnect.app/Contents/Resources/Audio/`. Instale esse componente para receber dispositivos virtuais. A oferta de dispositivos físicos usa Core Audio. O macOS pode pedir acesso ao microfone na primeira captura. No card deste computador, abra Alto-falante ou Microfone. Quando o HAL instalado é anterior ao incluído no app, o botão mostra as duas versões e abre o instalador do macOS. O pacote 1.3 recarrega o Core Audio ao concluir, interrompendo brevemente o áudio local. Mantenha o diálogo aberto para que o Deskonnect detecte o componente.
- **Windows** usa WASAPI para os dispositivos físicos. Para habilitar os dispositivos virtuais, o pacote Windows precisa incluir o adaptador WaveRT assinado para a arquitetura instalada. Em um terminal elevado, execute `deskonnect-audio-endpoint.exe install-driver` junto aos arquivos instalados. `remove-driver` remove a instância do adaptador. O Windows gerencia o pacote no Driver Store.

## HAL da build local

Na raiz do repositório, use `npm run hal:install` para instalar apenas o HAL da build desktop e `npm run hal:uninstall` para remover o plug-in e seu recibo. O macOS solicita autorização administrativa para as alterações. Se o pacote ainda precisar ser gerado, execute `npm run configure` e `cmake --build build/desktop --config Release --target deskonnect-audio-package`. No Windows e no Linux, ambos os scripts informam que o HAL é exclusivo do macOS e encerram com sucesso.

## Gerar os componentes

O build desktop do macOS gera o plug-in HAL e o pacote opcional. `DESKONNECT_INSTALLER_IDENTITY` seleciona a identidade Developer ID Installer. `APPLE_CODESIGN_DEV` seleciona a identidade do binário. Builds locais usam assinatura ad hoc no plug-in.

No Windows, use o ambiente de desenvolvimento do Visual Studio com SDK e WDK correspondentes. Os comandos abaixo preparam uma cópia do exemplo WaveRT da Microsoft na revisão usada pelo Deskonnect e compilam a solução localmente.

```powershell
python tauri-ui/native/audio/windows/prepare-driver.py build/audio-wdk
msbuild build/audio-wdk/audio/simpleaudiosample/SimpleAudioSample.sln /m /p:Configuration=Release /p:Platform=x64
```

Para ARM64, selecione a plataforma ARM64. Conclua a assinatura do pacote antes de distribuí-lo. Ao configurar o desktop, forneça `-DDESKONNECT_WINDOWS_AUDIO_PACKAGE_DIR=<diretório>` apontando para `DeskonnectAudio.inf`, `DeskonnectAudio.cat` e `DeskonnectAudio.sys`. Builds sem esse pacote podem oferecer dispositivos físicos a uma máquina que tenha suporte virtual. [Exemplo WDK da Microsoft](https://github.com/microsoft/Windows-driver-samples/tree/bc620750290b6bd463a8168ade5e54255ab9cac7/audio/simpleaudiosample)

Para habilitar o download após a assinatura, publique os três arquivos com os nomes `DeskonnectAudio.inf`, `DeskonnectAudio.sys` e `DeskonnectAudio.cat` em URLs versionadas. No manifesto `cli/install/manifests/win32-<arquitetura>.json`, registre um array `audioDriver` com um objeto `{ "url": "...", "sha256": "..." }` por arquivo. O catálogo deve corresponder ao INF e ao SYS publicados. A validação de assinatura na instalação cabe ao Windows.

## Testes locais

Na raiz do projeto, os comandos a seguir exercitam os cards e o canal de mídia. O teste de mídia usa Qt Network, libSRTP 2, OpenSSL, Python e endpoints de teste. A build do aplicativo inclui a biblioteca SRTP estaticamente. A aba Activity informa o transporte do último bloco e as contagens de blocos UDP, TLS e perdidos por rota. A opção `--pipewire` acrescenta travessia com nós reais e verifica sua remoção após a queda do processo. Execute os testes PipeWire em uma sessão isolada com WirePlumber.

```sh
node --test tauri-ui/tests/discovery.test.cjs
sh tauri-ui/tests/test-audio-link.sh --pipewire
python3 tauri-ui/tests/pipewire_audio.py
```

O teste do HAL carrega o bundle compilado dentro do processo de teste e verifica enumeração, níveis PCM nas duas direções, propriedade da rota, revogação e expiração após perda do processo controlador.

```sh
clang++ -std=c++17 tauri-ui/tests/macos_audio_driver.cpp -framework CoreAudio -framework CoreFoundation -o /tmp/deskonnect-hal-test
/tmp/deskonnect-hal-test build/desktop/lib/DeskonnectAudio.driver/Contents/MacOS/DeskonnectAudio
```

Na homologação do instalador em macOS e Windows, confira no seletor de um aplicativo que nenhum dispositivo está disponível antes da autorização. Ative cada tipo separadamente, envie um tom conhecido, teste o volume do aplicativo e o mute e revogue com o aplicativo aberto. Repita ao desconectar o dispositivo físico e ao encerrar abruptamente cada participante.

Para testar a instalação já entregue, com o componente virtual instalado e as rotas em repouso, execute `python3 tauri-ui/tests/installed_audio.py <caminho-do-helper>`. O teste consulta os dispositivos enumerados pelo sistema, abre os dois endpoints virtuais sem acessar o microfone físico, encerra cada processo e verifica a remoção independente.
