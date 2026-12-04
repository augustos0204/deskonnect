# Protótipo Liquid Glass

A partir da raiz do repositório:

```sh
python3 -m http.server 4173 --bind 127.0.0.1 --directory tauri-ui/prototype
```

Abra http://127.0.0.1:4173. O servidor entrega apenas os arquivos do protótipo. Encerre com Ctrl+C.

A mesa abre com dois computadores demonstrativos. Para experimentar a descoberta, encerre o servidor e escolha **Conectar a um servidor**. **Simular evento** permite testar admissão, permissão e falhas. Os dados vivem na memória da aba e reiniciam ao recarregar. O protótipo não invoca o Tauri ou acessa dispositivos da rede.

## TO-DO da primeira revisão

- [x] Mesa responsiva, arraste com prévia, posição por teclado e inspetor.
- [x] Descoberta, salvos, endereço manual, conexão, confiança e permissões.
- [x] Configuração por categoria, regras do servidor, ajuda e atividade destacável.
- [x] Validar os fluxos no navegador e conferir o layout em janela estreita.
