// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
function createLogView(reportError) {
  const t = window.deskI18n.translate;
  const list = document.getElementById("logs");
  const copy = document.getElementById("copyLogs");
  const clear = document.getElementById("clearLogs");
  const pause = document.getElementById("pauseLogs");
  let lines = [], paused = false;
  function buttons() {
    document.getElementById("logEmpty").hidden = !!list.childElementCount;
    copy.disabled = !list.childElementCount;
    clear.disabled = !lines.length && !list.childElementCount;
  }
  function item(text) {
    const el = document.createElement("li");
    el.textContent = text;
    return el;
  }
  function redraw() {
    list.replaceChildren(...lines.map(item));
    buttons();
  }
  pause.onclick = () => {
    paused = !paused;
    pause.textContent = paused ? t("Retomar") : t("Pausar");
    pause.setAttribute("aria-pressed", String(paused));
    if (!paused) redraw();
  };
  window.addEventListener("desk-language", () => { pause.textContent = paused ? t("Retomar") : t("Pausar"); });
  copy.onclick = async () => {
    try { await navigator.clipboard.writeText([...list.children].map(row => row.textContent).join("\n")); }
    catch { reportError(t("Não foi possível copiar. Selecione e copie as linhas da atividade.")); }
  };
  buttons();
  return {
    snapshot: () => lines.slice(),
    replace(next) {
      lines = next.slice(0, 300);
      if (!paused || !lines.length) redraw();
      else buttons();
    },
    append(text) {
      lines.unshift(text);
      if (lines.length > 300) lines.pop();
      if (!paused) {
        list.prepend(item(text));
        if (list.childElementCount > 300) list.lastElementChild.remove();
      }
      buttons();
    }
  };
}
