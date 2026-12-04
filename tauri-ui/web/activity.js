// SPDX-License-Identifier: GPL-2.0-only WITH LicenseRef-OpenSSL-Exception
const channel = new BroadcastChannel("deskonnect-activity");
const logs = document.getElementById("logs");
function row(text) {
  const item = document.createElement("li");
  item.textContent = text;
  return item;
}
channel.onmessage = ({data}) => {
  if (Array.isArray(data?.lines)) logs.replaceChildren(...data.lines.slice(0,300).map(row));
  else if (typeof data?.line === "string") {
    logs.prepend(row(data.line));
    if (logs.childElementCount > 300) logs.lastElementChild.remove();
  }
  document.getElementById("logEmpty").hidden = !!logs.childElementCount;
};
channel.postMessage("snapshot");
