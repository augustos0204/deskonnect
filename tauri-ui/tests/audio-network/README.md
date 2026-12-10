# Comparação local de transporte de áudio

O experimento mede quanto tempo um bloco de PCM leva da geração à leitura pelo alto-falante simulado. Os containers compartilham o relógio monotônico da VM. Cada bloco tem sequência e timestamp, com 5 ms de PCM estéreo S16 a 48 kHz. O receptor consome 240 quadros por vez, no ritmo da reprodução.

| Variante | Caminho de mídia |
|---|---|
| A | AudioLink do commit `398a400135f17e8b9d9a7ea10a4d56ab4489446e`, PCM sobre TLS/TCP |
| B | AudioLink de produção com filas limitadas e entrega cadenciada, mesmo PCM sobre TLS/TCP |
| C | Protótipo SRTP/UDP com libsrtp2, mesmo PCM, janela de reordenação de 10 ms e fila de reprodução de B |

## Reproduzir no ambiente local

Com Docker, Git e Python 3 disponíveis, execute na raiz do checkout que contém o commit de referência.

```sh
python3 tauri-ui/tests/audio-network/compare.py --seconds 8 --repeats 3 --output /tmp/deskonnect-audio.json
```

O script cria uma rede Docker isolada. O netem atua na saída do emissor. Há três cenários: rede sem degradação induzida, atraso de 5 ± 2 ms com 1% de perda aleatória e atraso de 2 ms com uma interrupção total solicitada de 300 ms. O tempo de execução de `docker exec` e `tc` também participa da duração efetiva da interrupção. A ordem A/B/C gira a cada repetição.

O campo `received` conta os blocos efetivamente consumidos. Os percentis incluem somente esses blocos. `longestMissingMs` inclui perdas no início e no fim do ensaio; `maxGapMs` mede o maior intervalo entre dois consumos. Após a interrupção, `recoveryMs` mede o tempo entre a restauração da rede e o consumo do primeiro bloco gerado depois dela. Um valor nulo no cenário de interrupção significa que nenhum bloco novo foi observado após a restauração.

O ensaio isola a mídia. A reconexão com renovação de ticket e aprovação é exercitada separadamente por `sh tauri-ui/tests/test-audio-link.sh`. O protótipo C usa uma chave efêmera por execução e não implementa negociação de sessão nem ocultação de perdas. O benchmark usa dispositivos sintéticos e não mede as latências do HAL, do mixer do Windows ou do DAC.

## Resultados locais

Três ensaios de oito segundos por célula, 4.800 blocos esperados por célula. Os percentis abaixo são as medianas dos percentis por ensaio. A coluna de retomada mostra a mediana entre as execuções que retomaram.

| Rede | Variante | Blocos consumidos | p95 (ms) | p99 (ms) | Retomada (ms) |
|---|---|---:|---:|---:|---:|
| clean | A | 4800 | 6.75 | 7.09 | — |
| clean | B | 4800 | 6.21 | 6.75 | — |
| clean | C | 4800 | 6.39 | 6.58 | — |
| jitter-loss | A | 4800 | 60.45 | 60.70 | — |
| jitter-loss | B | 4799 | 31.79 | 32.50 | — |
| jitter-loss | C | 4753 | 21.26 | 25.06 | — |
| outage | A | 1808 | 11.31 | 11.86 | sem retomada |
| outage | B | 4384 | 46.09 | 46.63 | 378.09 |
| outage | C | 4576 | 20.94 | 21.56 | 16.54 |

**Decisão inicial da comparação A/B/C.** Manter B como padrão naquele momento. Em rede limpa o p95 das três variantes ficou próximo. Com perda, C reduziu a latência e entregou menos blocos que B. Após interrupção, C voltou a entregar áudio recente substancialmente antes. Isso justifica continuar avaliando C para redes instáveis. A migração de produção depende de comparar o impacto audível das perdas, validar Mac → Windows com hardware e negociar a mídia com fallback para TLS.

[Resultados individuais dos 27 ensaios](results.json)

## Validação do transporte integrado

A implementação de produção prefere SRTP quando os dois participantes negociam a extensão e o emissor recebe confirmação de entrega por UDP. O teste D usa o AudioLink do aplicativo, incluindo troca de chaves, autorização por ticket e fallback. Execute na raiz:

```sh
python3 tauri-ui/tests/audio-network/compare.py --production --seconds 8 --repeats 1 --output /tmp/deskonnect-production.json
```

Na rodada local de seis cenários, o p95 foi 5,83 ms em rede limpa e 25,27 ms com jitter e perda. Neste último, o receptor consumiu 1.582 de 1.600 blocos. Com UDP bloqueado durante dois segundos e TCP disponível, o emissor alternou de SRTP para TLS e voltou a SRTP. O maior intervalo entre consumos foi de 225,09 ms. Após a queda de toda a rede, o consumo de um bloco novo levou 86,45 ms desde a restauração. A versão anterior do Deskonnect transmitiu e recebeu via TLS, com 1.600 blocos consumidos em cada sentido. Cada resultado corresponde a uma execução com endpoints sintéticos. A homologação em hardware Mac → Windows segue pendente.

[Resultados individuais do transporte integrado](production-results.json)

## Recuperação seletiva

Execute `python3 tauri-ui/tests/audio-network/compare.py --repair-comparison --seconds 8 --repeats 1 --output /tmp/repair.json` para bloquear em Docker um pacote UDP a cada 32 pelo número de sequência RTP. A comparação mantém a mesma taxa de captura, janela de reordenação e regra de perda. Em oito segundos, o receptor simulado consumiu 1.550 dos 1.600 blocos com a recuperação desligada. Com a recuperação negociada, consumiu todos os 1.600, com 50 reenvios. [Resultados do ensaio](repair-results.json)
