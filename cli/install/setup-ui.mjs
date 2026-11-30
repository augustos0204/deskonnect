// SPDX-License-Identifier: MIT
import { stripVTControlCharacters } from 'node:util';

const stages = ['Verificando o ambiente', 'Verificando ferramentas e SDKs', 'Preparando os fontes',
                'Compilando o aplicativo', 'Instalando o aplicativo'];
const done = ['Ambiente verificado', 'Ferramentas e SDKs disponíveis', 'Fontes preparados',
              'Aplicativo compilado', 'Aplicativo instalado'];
const thanks = 'Obrigado por apoiar Augustos0204 e a NoctaCore!';
const support = 'https://github.com/augustos0204/deskonnect';
const logo = [
  ['╭────────────╮', ''],
  ['│            │', ''],
  ['│     ', '╭────────────╮'],
  ['╰─────', '┤            │'],
  ['',      '      │            │'],
  ['',      '      ╰────────────╯'],
];
const clean = text => stripVTControlCharacters(text).replace(/[\x00-\x1f\x7f]/g, ' ').trimEnd();

export function setupLogger(stream = process.stderr, env = process.env) {
  const interactive = Boolean(stream.isTTY && env.TERM !== 'dumb' && !env.CI &&
                              stream.columns >= 40 && stream.rows >= 22);
  const color = interactive && !('NO_COLOR' in env);
  const paint = (code, text) => color ? `\x1b[${code}m${text}\x1b[0m` : text;
  const writeLine = text => stream.write(text + '\n');
  let stage = -1, started = 0, timer, active = false, previousFrame;
  const logs = [];
  const platform = {darwin: 'macOS', win32: 'Windows', linux: 'Linux'}[process.platform] || process.platform;
  const arch = process.platform === 'darwin' && process.arch === 'arm64' ? 'Apple Silicon' : process.arch;

  function frame(state = 'running', message = '') {
    const width = Math.max(8, Math.min(stream.columns - 5, 72));
    const clip = text => text.length > width ? text.slice(0, width - 1) + '…' : text;
    const row = (text = '', tone = '') => {
      const visible = clip(text);
      return '│ ' + (tone ? paint(tone, visible) : visible) + ' '.repeat(width - visible.length) + ' │';
    };
    const rule = title => '├─ ' + title + ' ' + '─'.repeat(Math.max(0, width - title.length - 1)) + '┤';
    const lines = ['┌' + '─'.repeat(width + 2) + '┐'];
    const labels = ['', '', 'Deskonnect', 'Instalação local', platform + ' · ' + arch, ''];
    for (const [i, [back, front]] of logo.entries()) {
      const glyph = back + front;
      const text = glyph.padEnd(23) + labels[i];
      if (text.length > width) lines.push(row(text));
      else lines.push('│ ' + paint('36', back) + paint('96', front) + ' '.repeat(23 - glyph.length) +
        (i === 2 ? paint('1', labels[i]) : labels[i]) + ' '.repeat(width - text.length) + ' │');
    }
    lines.push(rule('Progresso'));
    const completed = state === 'success' ? stages.length : Math.max(stage, 0);
    const seconds = Math.floor((Date.now() - started) / 1000);
    const elapsed = String(Math.floor(seconds / 60)).padStart(2, '0') + ':' + String(seconds % 60).padStart(2, '0');
    for (const [i, name] of stages.entries()) {
      if (i < completed) lines.push(row('✓ ' + done[i], '32'));
      else if (i === stage) lines.push(row((state === 'error' ? '✗ ' : '› ') + name + '  ' + elapsed, state === 'error' ? '31' : '96'));
      else lines.push(row('· ' + name, '2'));
    }
    lines.push(row('█'.repeat(completed * 3) + '░'.repeat((5 - completed) * 3) + '   ' + completed + ' de 5 concluídas'));
    const title = state === 'error' ? 'Erro de instalação' : state === 'success' ? 'Instalação concluída' :
      stage === 3 ? 'Saída da compilação' : 'Atividade';
    lines.push(rule(title));
    if (state === 'running') {
      const count = Math.max(1, Math.min(5, stream.rows - lines.length - 4));
      for (let i = 0; i < count; i++) lines.push(row(logs.slice(-count)[i] || ''));
    } else {
      const details = state === 'success' ? ['Aplicativo: ' + message, thanks, support] :
        [...logs.slice(-3), ...message.split(/\r?\n/)];
      for (const detail of details) {
        const text = clean(detail);
        for (let i = 0; i < Math.max(1, text.length); i += width) lines.push(row(text.slice(i, i + width)));
      }
    }
    const footer = state === 'running' && width < 45 ? 'Ctrl+C  Cancelar' :
      'Augustos0204 · NoctaCore' + (state === 'running' ? '   Ctrl+C  Cancelar' : '');
    lines.push('├' + '─'.repeat(width + 2) + '┤', row(footer),
      '└' + '─'.repeat(width + 2) + '┘');
    return lines.join('\n');
  }

  function render() {
    const text = frame();
    if (text !== previousFrame) stream.write('\x1b[H' + text + '\x1b[J');
    previousFrame = text;
  }
  function restore() {
    if (!active) return;
    active = false;
    clearInterval(timer);
    stream.write('\x1b[?25h\x1b[?1049l');
    process.off('exit', restore);
    process.off('SIGINT', interrupt);
    process.off('SIGTERM', terminate);
  }
  function interrupt() { restore(); process.exit(130); }
  function terminate() { restore(); process.exit(143); }

  return {
    interactive,
    banner() {
      started = Date.now();
      if (!interactive) { writeLine('Deskonnect · Instalação local · ' + platform + ' ' + arch); return; }
      active = true;
      stream.write('\x1b[?1049h\x1b[?25l');
      process.once('exit', restore);
      process.once('SIGINT', interrupt);
      process.once('SIGTERM', terminate);
      timer = setInterval(render, 150);
      timer.unref();
      render();
    },
    next() {
      stage++;
      started = Date.now();
      logs.length = 0;
      if (interactive) render();
      else writeLine('[' + '#'.repeat(stage) + '-'.repeat(5 - stage) + ']  ' + (stage + 1) + '/5  ' + stages[stage]);
    },
    output(text) {
      if (!interactive) { writeLine(text); return; }
      const line = clean(text);
      if (line) {
        logs.push(line);
        if (logs.length > 5) logs.shift();
      }
    },
    success(target) {
      restore();
      if (interactive) writeLine(frame('success', target));
      else writeLine('[#####]  Instalação concluída\nAplicativo: ' + target + '\n' + thanks + '\n' + support);
    },
    fail(error) {
      restore();
      if (interactive) writeLine(frame('error', error.message));
      else writeLine('ERRO  Deskonnect / ' + (stages[stage] ?? 'Inicialização') + '\n' + error.message);
    },
  };
}
