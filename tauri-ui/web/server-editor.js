// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
(() => {
  const t = window.deskI18n.translate;
  const id = name => document.getElementById(name);
  const editor = id("serverEditor"), form = id("serverRules"), message = id("serverEditorMessage");
  let profile, draft, revision, pending = false, dirty = false;
  function field(parent, label, value, choices, change) {
    const wrapper = document.createElement("label");
    wrapper.textContent = label + " ";
    const input = document.createElement(choices ? "select" : "input");
    for (const text of choices || []) input.add(new Option(t(text), text));
    input.value = value;
    input.oninput = () => { dirty = true; change(input.value); };
    wrapper.append(input);
    parent.append(wrapper);
    return input;
  }
  const list = text => text.split(",").map(x => x.trim()).filter(Boolean);
  function renderShortcuts() {
    const holder = id("serverShortcuts");
    holder.replaceChildren();
    [t("Próxima tela"), t("Travar ou liberar bordas"), t("Escolher tela")].forEach((label, index) => {
      const input = field(holder, label, draft.navigationKeys[index], null, value => { draft.navigationKeys[index] = value; });
      input.required = true;
      input.spellcheck = false;
    });
  }
  function access() {
    const locked = !profile?.writable || profile.externalConfig || pending;
    id("saveServer").disabled = locked;
    id("serverFields").disabled = locked;
    id("reloadServer").disabled = pending;
    id("closeEditor").disabled = pending;
  }
  function load() {
    revision = profile.editorRevision;
    draft = JSON.parse(JSON.stringify(profile.serverOptions));
    dirty = false;
    message.textContent = profile.externalConfig ? t("O servidor está usando um arquivo externo. Os campos abaixo mostram o perfil interno salvo. Para editar o arquivo ativo, abra-o no seu editor de texto.") :
      !profile.writable ? t("Este perfil permite apenas leitura.") : "";
    for (const input of form.querySelectorAll("[name]")) {
      const value = draft.options[input.name];
      if (input.type === "checkbox") input.checked = value;
      else input.value = value;
    }
    id("serverAliases").replaceChildren();
    for (const [name, aliases] of Object.entries(draft.aliases))
      field(id("serverAliases"), name, aliases.join(", "), null, value => { draft.aliases[name] = list(value); });
    const corners = id("serverCorners");
    corners.replaceChildren();
    for (const [name, corner] of Object.entries(draft.corners)) {
      const group = document.createElement("fieldset");
      const legend = document.createElement("legend");
      legend.textContent = name;
      group.append(legend);
      corners.append(group);
      const size = field(group, t("Tamanho (pixels)"), corner.size, null, v => { corner.size = Number(v); });
      Object.assign(size, {type:"number", min:0, max:999, required:true});
      [t("Superior esquerdo"),t("Superior direito"),t("Inferior esquerdo"),t("Inferior direito")].forEach((label, i) => {
        const wrapper = document.createElement("label"), input = document.createElement("input");
        input.type = "checkbox";
        input.checked = corner.blocked[i];
        input.oninput = () => { corner.blocked[i] = input.checked; };
        wrapper.append(input, " " + label);
        group.append(wrapper);
      });
    }
    const keyboards = id("serverKeyboards");
    keyboards.replaceChildren();
    const modifiers = ["Shift","Ctrl","Alt","Meta","Super","AltGr","Nenhum"];
    for (const [name, keyboard] of Object.entries(draft.keyboards)) {
      const group = document.createElement("details"), summary = document.createElement("summary");
      summary.textContent = name;
      group.append(summary);
      keyboards.append(group);
      keyboard.modifiers.forEach((mod, i) =>
        field(group, modifiers[i], modifiers[mod], modifiers, v => { keyboard.modifiers[i] = modifiers.indexOf(v); }));
      const fixes = ["Caps Lock half-duplex","Num Lock half-duplex","Scroll Lock half-duplex",t("Compatibilidade XTest/Xinerama"),t("Foco X11 alternativo")];
      fixes.forEach((label, i) => {
        const wrapper = document.createElement("label"), input = document.createElement("input");
        input.type = "checkbox";
        input.checked = i === 4 ? keyboard.weakFocus : keyboard.fixes[i];
        input.oninput = () => { if (i === 4) keyboard.weakFocus = input.checked; else keyboard.fixes[i] = input.checked; };
        wrapper.append(input, " " + label);
        group.append(wrapper);
      });
    }
    renderShortcuts();
    access();
  }
  function selectSection(key) {
    for (const section of form.querySelectorAll("[data-rules]")) section.hidden = section.dataset.rules !== key;
    for (const button of form.querySelectorAll("[data-rule]")) button.setAttribute("aria-pressed", String(button.dataset.rule === key));
  }
  for (const button of form.querySelectorAll("[data-rule]")) button.onclick = () => selectSection(button.dataset.rule);
  form.addEventListener("invalid", event => {
    const section = event.target.closest("[data-rules]");
    if (section) selectSection(section.dataset.rules);
  }, true);
  let returnPage, opener;
  for (const open of document.querySelectorAll("[data-server-editor]")) {
    open.disabled = true;
    open.onclick = () => {
      opener = open;
      returnPage = document.querySelector("[data-page][aria-current=page]");
      load();
      selectSection("sharing");
      for (const page of document.querySelectorAll("[data-page]")) {
        id(page.dataset.page).hidden = true;
        if (page.dataset.page === "preferences") page.setAttribute("aria-current","page");
        else page.removeAttribute("aria-current");
      }
      editor.hidden = false;
      editor.closest("main").scrollTop = 0;
      id("closeEditor").focus();
    };
  }
  form.oninput = () => { dirty = true; };
  form.onsubmit = async event => {
    event.preventDefault();
    if (pending || !profile.writable || profile.externalConfig || !form.reportValidity()) return;
    for (const input of form.querySelectorAll("[name]"))
      draft.options[input.name] = input.type === "checkbox" ? input.checked : input.type === "number" ? input.valueAsNumber : input.value;
    pending = true;
    access();
    message.textContent = t("Salvando…");
    try {
      await window.__TAURI__.core.invoke("control", {request:{action:"saveServerOptions",revision,options:draft}});
    } catch (e) { window.serverEditorUI.result(false, String(e)); }
  };
  const discard = () => !dirty || window.confirm(t("Descartar as alterações locais?"));
  id("reloadServer").onclick = () => { if (discard()) load(); };
  function leave() {
    if (editor.hidden) return true;
    if (pending || !discard()) return false;
    editor.hidden = true;
    return true;
  }
  id("closeEditor").onclick = () => {
    if (leave()) { returnPage.click(); opener.focus(); }
  };
  window.serverEditorUI = {
    leave,
    update(state) {
      profile = state;
      for (const open of document.querySelectorAll("[data-server-editor]")) open.disabled = !state.serverOptions;
      if (editor.hidden) return;
      access();
      if (!pending && state.editorRevision !== revision) {
        if (!dirty) load();
        else message.textContent = t("O perfil mudou. Recarregue para editar a versão atual.");
      }
    },
    offline() {
      pending = false;
      profile = {...profile,writable:false};
      access();
      message.textContent = t("O controlador foi encerrado. Reabra a sessão antes de salvar.");
    },
    result(ok, error) {
      pending = false;
      if (ok) load();
      access();
      message.textContent = ok ? t("Configuração salva.") : t(error);
    }
  };
})();
