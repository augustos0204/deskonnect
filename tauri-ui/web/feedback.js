// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
let lastFeedback;
window.addEventListener("desk-language", () => renderFeedback(lastFeedback));
function renderFeedback(state) {
  lastFeedback = state;
  const t = window.deskI18n.translate;
  const stage = document.querySelector("main");
  stage.replaceChildren();
  if (state?.kind === "lock" && typeof state.locked === "boolean") {
    const island = document.querySelector("#island").content.cloneNode(true);
    island.querySelector("strong").textContent = state.locked ? t("Bordas travadas") : t("Bordas liberadas");
    stage.append(island);
  } else if (state?.kind === "crossing" && ["left","right","top","bottom"].includes(state.edge)) {
    const wave = document.querySelector("#crossing").content.cloneNode(true);
    wave.firstElementChild.dataset.edge = state.edge;
    stage.append(wave);
  }
}
(async () => {
  let received = false;
  await window.__TAURI__.event.listen("feedback-update", event => { received = true; renderFeedback(event.payload); });
  const state = await window.__TAURI__.core.invoke("feedback_state");
  if (!received) renderFeedback(state);
})();
