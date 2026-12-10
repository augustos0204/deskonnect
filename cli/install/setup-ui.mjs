// SPDX-License-Identifier: MIT
import {createRequire} from 'node:module';
import {stripVTControlCharacters} from 'node:util';

const require = createRequire(import.meta.url);
const installStages = ['Verificando o ambiente', 'Verificando ferramentas e SDKs', 'Preparando os fontes',
  'Compilando o aplicativo', 'Instalando o aplicativo'];
const installDone = ['Ambiente verificado', 'Ferramentas e SDKs disponíveis', 'Fontes preparados',
  'Aplicativo compilado', 'Aplicativo instalado'];
const clean = text => stripVTControlCharacters(text).replace(/[\x00-\x1f\x7f]/g, ' ').trimEnd();
const duration = ms => ms < 1000 ? '<1 s' : Math.floor(ms / 1000) + ' s';

export function setupLogger(stream = process.stderr, env = process.env, task = {},
                            {input = process.stdin, now = performance.now.bind(performance)} = {}) {
  const {stages = task.service ? [...installStages, 'Registrando o serviço do Windows'] : [...installStages],
    done = task.service ? [...installDone, 'Serviço em execução'] : [...installDone], heading = 'Instalação local',
    successTitle = 'Instalação concluída', errorTitle = 'Erro de instalação'} = task;
  if (task.audio) {
    stages.push('Preparando áudio virtual');
    done.push('Áudio virtual preparado');
  }
  const platform = {darwin: 'macOS', win32: 'Windows', linux: 'Linux'}[process.platform] || process.platform;
  const host = platform + ' · ' + process.arch;
  const interactive = Boolean(input.isTTY && stream.isTTY && env.TERM !== 'dumb' && !env.CI &&
                              stream.columns >= 40 && stream.rows >= 22);
  const tint = (code, text) => 'NO_COLOR' in env ? text : '\x1b[' + code + 'm' + text + '\x1b[0m';
  const print = text => stream.write(text + '\n');
  let term, timer, started, stage = -1, selected = null, logsOpen = false, offset = 0, lastFrame;
  let confirmAudio;
  const times = [];
  const logs = stages.map(() => []);
  let failedTarget, firstDiagnostic;
  const transfers = new Map();
  // Hit targets are regenerated with the frame, including after a resize.
  let targets = [];
  const total = stages.length;

  function frame() {
    const time = now();
    const width = Math.max(12, Math.min(stream.columns - 1, 125));
    const wide = width >= 94;
    const leftWidth = wide ? 39 : width;
    const rightWidth = wide ? width - leftWidth - 4 : width;
    const clip = (value, length) => value.length <= length ? value : value.slice(0, Math.max(0, length - 1)) + '…';
    const title = 'Etapas  ·  ' + Math.floor((time - started) / 1000) + ' s no total';
    const lines = [tint('38;5;147', ' ╭──╮'),
      tint('38;5;147', ' ╰─╭──╮') + '  ' + tint('1', 'Deskonnect') + '   ' + heading,
      tint('38;5;122', '   ╰──╯') + '  ' + host, '─'.repeat(width)];
    const index = selected ?? stage;
    const elapsed = i => times[i] === undefined ? '—' : duration((times[i + 1] ?? time) - times[i]);
    const spinner = ['⠋','⠙','⠹','⠸','⠼','⠴','⠦','⠧'][Math.floor((time - started) / 150) % 8];
    const left = [title, ...stages.map((name, i) => {
      const prefix = (selected === i ? '›' : ' ') + (i < stage ? '✓ ' : i === stage ? spinner + ' ' : '· ');
      return clip(prefix + (i < stage ? done[i] : name), leftWidth - elapsed(i).length - 2)
        .padEnd(leftWidth - elapsed(i).length - 1) + elapsed(i);
    }), Math.max(0, stage) + ' de ' + total + ' concluídas'];
    const detailTitle = logsOpen ? 'Logs · ' + (stages[index] ?? heading) :
      transfers.size && index === stage ? 'Downloads' : index === 3 && !task.stages ? 'Saída da compilação' : 'Atividade';
    const right = [clip(detailTitle, rightWidth)];
    if (!logsOpen && index === stage) for (const [name, {received, size}] of transfers) {
      const fraction = Math.min(1, received / size), blocks = Math.floor(fraction * 10);
      const bar = size > 0 ? '█'.repeat(blocks) + '░'.repeat(10 - blocks) + ' ' + Math.floor(fraction * 100) + '%' : 'Baixando';
      right.push(clip(bar + '  ' + (received / 1048576).toFixed(1) + ' MiB  ' + name, rightWidth));
    }
    const history = logs[index] ?? [];
    const capacity = Math.max(1, stream.rows - lines.length - (wide ? 0 : left.length + 1) - right.length - 4);
    const count = logsOpen ? capacity : Math.min(5, capacity);
    offset = Math.min(offset, Math.max(0, history.length - count));
    right.push(...history.slice(Math.max(0, history.length - offset - count), history.length - offset).map(s => clip(s, rightWidth)));
    if (right.length === 1) right.push(index > stage ? 'Etapa pendente' : 'Aguardando atividade…');
    targets = stages.map((_, i) => ({y: lines.length + 2 + i, x: 1, end: leftWidth, stage: i}));
    const styleLeft = (s, i) => tint(i === 0 || i === stage + 1 ? '38;5;147' : i > 0 && i <= stage ? '38;5;122' : '0', s);
    if (wide) {
      for (let i = 0; i < Math.max(left.length, right.length); i++)
        lines.push(styleLeft((left[i] || '').padEnd(leftWidth), i) + '  │ ' + (right[i] || ''));
    } else lines.push(...left.map(styleLeft), '', ...right);
    const button = logsOpen ? '[Esc] Voltar' : '[L] Ver logs';
    targets.push({y: lines.length + 1, x: 1, end: button.length});
    lines.push(tint('38;5;147', button), '─'.repeat(width),
      clip('Tab / ↑↓ Navegar   Enter Selecionar   Ctrl+C Cancelar', width));
    if (confirmAudio) {
      lines.length = Math.min(lines.length - 3, stream.rows - 4);
      const y = lines.length + 3;
      lines.push('Preparar microfone e alto-falante', 'virtuais? [s/N]', '[S] Sim     [N] Pular');
      targets = [{x: 1, end: 7, y, choice: 's'}, {x: 13, end: 21, y, choice: 'n'}];
    }
    return lines.slice(0, Math.max(1, stream.rows)).join('\n');
  }

  function render() {
    const next = frame();
    // Erase the remainder of each row when a shorter label replaces it.
    if (next !== lastFrame) stream.write('\x1b[H' + next.replaceAll('\n', '\x1b[K\n') + '\x1b[J');
    lastFrame = next;
  }
  function key(name) {
    if (name === 'CTRL_C') return interrupt();
    if (confirmAudio) {
      if (!['s','S','n','N','ENTER','ESCAPE'].includes(name)) return;
      const resolve = confirmAudio;
      confirmAudio = undefined;
      resolve(name.toLowerCase() === 's');
      render();
      return;
    }
    if (name === 'ESCAPE') { logsOpen = false; selected = null; offset = 0; }
    else if (name === 'l' || name === 'L' || name === 'ENTER') { logsOpen = !logsOpen; offset = 0; }
    else if (logsOpen && (name === 'UP' || name === 'DOWN')) offset = Math.max(0, offset + (name === 'UP' ? 1 : -1));
    else if (['UP','DOWN','TAB','SHIFT_TAB'].includes(name)) {
      selected = ((selected ?? Math.max(0, stage)) + (['UP','SHIFT_TAB'].includes(name) ? -1 : 1) + total) % total;
      offset = 0;
    } else return;
    render();
  }
  function mouse(name, {x, y}) {
    if (confirmAudio) {
      const hit = targets.find(t => t.y === y && x >= t.x && x <= t.end);
      if (hit && name === 'MOUSE_LEFT_BUTTON_PRESSED') key(hit.choice);
      return;
    }
    if (name.startsWith('MOUSE_WHEEL_')) {
      logsOpen = true;
      key(name === 'MOUSE_WHEEL_UP' ? 'UP' : 'DOWN');
    } else if (name === 'MOUSE_LEFT_BUTTON_PRESSED') {
      const hit = targets.find(t => t.y === y && x >= t.x && x <= t.end);
      if (!hit) return;
      if (hit.stage === undefined) return key(logsOpen ? 'ESCAPE' : 'l');
      selected = hit.stage; offset = 0;
      render();
    }
  }
  function restore() {
    if (!term) return;
    clearInterval(timer);
    term.removeListener('key', key);
    term.removeListener('mouse', mouse);
    term.grabInput(false);
    term = undefined;
    stream.write('\x1b[?25h\x1b[?1049l');
    process.off('exit', restore);
    process.off('SIGINT', interrupt);
    process.off('SIGTERM', terminate);
  }
  function interrupt() { restore(); process.exit(130); }
  function terminate() { restore(); process.exit(143); }

  function finish(error, message) {
    const end = now();
    restore();
    if (interactive) {
      print('Etapas · ' + Math.floor((end - started) / 1000) + ' s no total');
      stages.forEach((name, i) => {
        if (times[i] === undefined) return print('· ' + name + '  —');
        const failed = error && i === stage;
        print((failed ? '✗ ' + name : '✓ ' + done[i]) + '  ' + duration((times[i + 1] ?? end) - times[i]));
      });
      print((error ? Math.max(0, stage) : total) + ' de ' + total + ' concluídas');
    }
    if (!interactive && started !== undefined) print('Tempo total: ' + Math.floor((end - started) / 1000) + ' s');
    if (error && interactive && logs[stage]?.length) {
      const tail = logs[stage].slice(-3);
      const diagnostics = [failedTarget, firstDiagnostic].filter(line => line && !tail.includes(line));
      print([...diagnostics, ...tail].join('\n'));
    }
    message = message.split('\n').map(clean).join('\n');
    if (error) print('ERRO  Deskonnect / ' + (stages[stage] ?? 'Inicialização') + '\n' + errorTitle + '\n' + message);
    else print('[' + '#'.repeat(total) + ']  ' + successTitle + '\n' + message);
  }
  return {
    interactive,
    banner() {
      started = now();
      if (!interactive) return print('Deskonnect · ' + heading + ' · ' + host);
      term = require('terminal-kit').createTerminal({stdin: input, stdout: stream, stderr: stream, generic: 'xterm'});
      process.once('exit', restore);
      process.once('SIGINT', interrupt);
      process.once('SIGTERM', terminate);
      stream.write('\x1b[?1049h\x1b[?25l');
      term.on('key', key);
      term.on('mouse', mouse);
      term.grabInput({mouse: 'button'});
      timer = setInterval(render, 150);
      timer.unref();
      render();
    },
    askAudio() {
      selected = null;
      logsOpen = false;
      return new Promise(resolve => { confirmAudio = resolve; render(); });
    },
    stageResult(label) { done[stage] = label; },
    withNativeTerminal(action) {
      if (!interactive) return action();
      term.grabInput(false);
      stream.write('\x1b[?25h');
      try { return action(); }
      finally {
        stream.write('\x1b[2J\x1b[?25l');
        term.grabInput({mouse: 'button'});
        lastFrame = undefined;
        render();
      }
    },
    next() {
      times[++stage] = now();
      failedTarget = firstDiagnostic = undefined;
      transfers.clear();
      if (interactive) render();
      else print('[' + '#'.repeat(stage) + '-'.repeat(total - stage) + ']  ' + (stage + 1) + '/' + total + '  ' + stages[stage]);
    },
    progress(name, received, size) { if (interactive) transfers.set(name, {received, size}); },
    clearProgress() { if (interactive && transfers.size) { render(); transfers.clear(); } },
    output(text) {
      if (!interactive) return print(text);
      const line = clean(text);
      if (!line || !logs[stage]) return;
      if (logsOpen && offset && (selected ?? stage) === stage) offset++;
      // Parallel Ninja jobs can finish long after the compiler reported its error.
      if (!failedTarget && /^FAILED:/i.test(line)) failedTarget = line;
      if (!firstDiagnostic && /(?:\b(?:error|erro|erreur|fehler)\b(?:\s+fatal)?(?:\s+[A-Z]+\d+)?\s*:|\b(?:C|LNK|RC)\d{4}\s*:|^CMake Error\b|^error\[E\d+\])/i.test(line))
        firstDiagnostic = line;
      logs[stage].push(line);
      if (logs[stage].length > 300) logs[stage].shift();
    },
    success(target) {
      finish(false, (task.heading ? target : 'Aplicativo: ' + target) +
        (task.stages ? '' : '\nObrigado por apoiar Augustos0204 e a NoctaCore!\nhttps://github.com/augustos0204/deskonnect'));
    },
    fail(error) { finish(true, error.message); },
  };
}
