// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
(() => {
  const storageKey = "deskonnect.interfaceLanguage";
  const catalogs = window.deskMessages;
  let locale = "pt";
  function translate(key, values = {}) {
    key = String(key ?? "");
    const catalog = catalogs[locale];
    const message = catalog && Object.hasOwn(catalog, key) ? catalog[key] : key;
    return message.replace(/\{(\w+)\}/g, (token, name) => Object.hasOwn(values, name) ? values[name] : token);
  }
  // Capture only the shipped markup before any controller or peer data is rendered.
  const bindings = [];
  const walker = document.createTreeWalker(document.documentElement, NodeFilter.SHOW_TEXT);
  while (walker.nextNode()) {
    const node = walker.currentNode;
    const source = node.data;
    if (Object.hasOwn(catalogs.en, source.trim()))
      bindings.push(() => { node.data = source.replace(source.trim(), () => translate(source.trim())); });
  }
  for (const el of document.querySelectorAll("[title],[aria-label],[placeholder]")) {
    for (const attr of ["title","aria-label","placeholder"]) {
      const key = el.getAttribute(attr);
      if (Object.hasOwn(catalogs.en, key)) bindings.push(() => el.setAttribute(attr, translate(key)));
    }
  }
  function setLanguage(code, persist = false) {
    if (!code) return;
    const base = code.toLowerCase().split(/[-_]/)[0];
    const next = base === "pt" || Object.hasOwn(catalogs, base) ? base : "en";
    if (persist) {
      try { if (localStorage.getItem(storageKey) !== next) localStorage.setItem(storageKey, next); } catch {}
    }
    if (locale === next) return;
    locale = next;
    document.documentElement.lang = ({pt:"pt-BR", zh:"zh-CN"})[locale] ?? locale;
    for (const apply of bindings) apply();
    window.dispatchEvent(new Event("desk-language"));
  }
  window.deskI18n = {translate, setLanguage};
  let initial = "en";
  try { initial = localStorage.getItem(storageKey) || initial; } catch {}
  setLanguage(initial);
  window.addEventListener("storage", e => { if (e.key === storageKey || e.key === null) setLanguage(e.newValue || "en"); });
})();
