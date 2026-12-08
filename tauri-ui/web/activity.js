// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
const channel = new BroadcastChannel("deskonnect-activity");
const view = createLogView(message => { document.getElementById("logMessage").textContent = message; });
channel.onmessage = ({data}) => {
  if (Array.isArray(data?.lines)) view.replace(data.lines);
  else if (typeof data?.line === "string") view.append(data.line);
};
document.getElementById("clearLogs").onclick = () => channel.postMessage("clear");
channel.postMessage("snapshot");

function updateWindowTitle() {
  window.__TAURI__?.window?.getCurrentWindow().setTitle(document.title).catch(console.error);
}
window.addEventListener("desk-language", updateWindowTitle);
updateWindowTitle();
