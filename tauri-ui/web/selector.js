// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
function render(state) {
  const screens = document.querySelector("ul");
  screens.replaceChildren();
  if (!Array.isArray(state?.choices)) return;
  for (const choice of state.choices) {
    if (!choice || typeof choice.name !== "string") continue;
    const item = document.createElement("li");
    item.textContent = choice.number + " · " + choice.name;
    item.setAttribute("aria-current", String(choice.name === state.selected));
    screens.append(item);
  }
}
(async () => {
  let received = false;
  await window.__TAURI__.event.listen("selector-update", event => { received = true; render(event.payload); });
  const snapshot = await window.__TAURI__.core.invoke("selector_state");
  if (!received) render(snapshot);
})();
