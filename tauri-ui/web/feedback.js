// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
let lastFeedback;
window.addEventListener("desk-language", () => renderFeedback(lastFeedback));
function showIsland(stage, text) {
  const island = document.querySelector("#island").content.cloneNode(true);
  island.querySelector("strong").textContent = text;
  stage.append(island);
}

function renderFeedback(state) {
  lastFeedback = state;
  const t = window.deskI18n.translate;
  const stage = document.querySelector("main");
  stage.replaceChildren();
  if (state?.kind === "lock" && typeof state.locked === "boolean") {
    showIsland(stage, state.locked ? t("Bordas travadas") : t("Bordas liberadas"));
  } else if (state?.kind === "switch" && typeof state.name === "string" && state.name) {
    showIsland(stage, state.number > 0 ? state.number + " · " + state.name : state.name);
  } else if (state?.kind === "crossing" && ["left","right","top","bottom"].includes(state.edge)) {
    const wave = document.querySelector("#crossing").content.cloneNode(true);
    wave.firstElementChild.dataset.edge = state.edge;
    wave.firstElementChild.dataset.phase = state.phase === "out" ? "out" : "in";
    const along = Number.isFinite(state.along) ? state.along : 68;
    const transform = {
      left: [0, along, 0], right: [136, along, 180],
      top: [along, 0, 90], bottom: [along, 136, -90]
    }[state.edge];
    const [x, y, angle] = transform;
    wave.querySelector(".contact").setAttribute("transform", `translate(${x} ${y}) rotate(${angle})`);
    stage.append(wave);
  }
}
(async () => {
  let received = false;
  await window.__TAURI__.event.listen("feedback-update", event => { received = true; renderFeedback(event.payload); });
  const state = await window.__TAURI__.core.invoke("feedback_state");
  if (!received) renderFeedback(state);
})();
