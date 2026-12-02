const DEFAULT_BASE_URL = "https://192.168.1.182:19443";
const input = document.getElementById("baseUrl");
const status = document.getElementById("status");

chrome.storage.local.get({ wylyn3dBaseUrl: DEFAULT_BASE_URL }).then((data) => {
  input.value = data.wylyn3dBaseUrl || DEFAULT_BASE_URL;
});

document.getElementById("save").addEventListener("click", async () => {
  const value = input.value.trim().replace(/\/+$/, "");
  try {
    const url = new URL(value);
    if (!/^https?:$/.test(url.protocol)) throw new Error();
    await chrome.storage.local.set({
      wylyn3dBaseUrl: url.origin + (url.pathname === "/" ? "" : url.pathname)
    });
    status.textContent = "Adresse enregistrée.";
  } catch (_) {
    status.textContent = "Adresse invalide. Exemple : https://192.168.1.182:19443";
  }
});
