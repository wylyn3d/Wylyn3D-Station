const MENU_LINK = "wylyn3d-send-link";
const MENU_IMAGE = "wylyn3d-send-image";
const MENU_PAGE = "wylyn3d-send-page";

const LEGACY_DEFAULT_BASE_URL = "http://192.168.1.182:18111";
const DEFAULT_BASE_URL = "https://192.168.1.182:19443";
const LAST_WYLYN3D_TAB_KEY = "wylyn3dLastActiveTabId";

function normaliseBaseUrl(value) {
  const raw = String(value || DEFAULT_BASE_URL).trim();
  try {
    const url = new URL(raw);
    if (!/^https?:$/.test(url.protocol)) throw new Error("Unsupported protocol");
    url.search = "";
    url.hash = "";
    url.pathname = url.pathname.replace(/\/+$/, "");
    return url.href.replace(/\/$/, "");
  } catch (_) {
    return DEFAULT_BASE_URL;
  }
}

async function getBaseUrl() {
  const data = await chrome.storage.local.get({ wylyn3dBaseUrl: DEFAULT_BASE_URL });
  return normaliseBaseUrl(data.wylyn3dBaseUrl);
}

function isMakerWorldUrl(value) {
  try {
    const url = new URL(value);
    return /^https?:$/.test(url.protocol) &&
      /(^|\.)makerworld\.com$/i.test(url.hostname);
  } catch (_) {
    return false;
  }
}

function isWylyn3dUrl(value, baseUrl) {
  try {
    const url = new URL(value);
    const base = new URL(baseUrl);
    const basePath = base.pathname.replace(/\/+$/, "");
    return url.origin === base.origin &&
      (basePath === "" || url.pathname === basePath || url.pathname.startsWith(basePath + "/"));
  } catch (_) {
    return false;
  }
}

async function rememberWylyn3dTab(tabId) {
  if (!Number.isInteger(tabId)) return;
  try {
    const tab = await chrome.tabs.get(tabId);
    const baseUrl = await getBaseUrl();
    if (isWylyn3dUrl(tab.url || "", baseUrl)) {
      await chrome.storage.local.set({ [LAST_WYLYN3D_TAB_KEY]: tabId });
    }
  } catch (_) {
    // L'onglet peut avoir été fermé entre-temps.
  }
}

// Mémorise l'onglet Wylyn3D qui était actif juste avant l'ouverture
// ou l'activation d'un autre onglet (notamment MakerWorld).
chrome.tabs.onActivated.addListener(async (activeInfo) => {
  if (Number.isInteger(activeInfo.previousTabId)) {
    await rememberWylyn3dTab(activeInfo.previousTabId);
  }
  await rememberWylyn3dTab(activeInfo.tabId);
});

// Certains navigateurs exposent openerTabId, mais on ne dépend plus
// exclusivement de cette relation.
chrome.tabs.onCreated.addListener(async (tab) => {
  if (Number.isInteger(tab.openerTabId)) {
    await rememberWylyn3dTab(tab.openerTabId);
  }
});

chrome.tabs.onUpdated.addListener(async (tabId, changeInfo, tab) => {
  if (changeInfo.url && tab.active) {
    const baseUrl = await getBaseUrl();
    if (isWylyn3dUrl(changeInfo.url, baseUrl)) {
      await chrome.storage.local.set({ [LAST_WYLYN3D_TAB_KEY]: tabId });
    }
  }
});

chrome.tabs.onRemoved.addListener(async (tabId) => {
  const data = await chrome.storage.local.get({ [LAST_WYLYN3D_TAB_KEY]: null });
  if (data[LAST_WYLYN3D_TAB_KEY] === tabId) {
    await chrome.storage.local.remove(LAST_WYLYN3D_TAB_KEY);
  }
});

function createMenus() {
  chrome.contextMenus.removeAll(() => {
    chrome.contextMenus.create({
      id: MENU_LINK,
      title: "Envoyer le modèle vers Wylyn3D",
      contexts: ["link"],
      documentUrlPatterns: ["*://makerworld.com/*", "*://*.makerworld.com/*"]
    });
    chrome.contextMenus.create({
      id: MENU_IMAGE,
      title: "Envoyer l’image vers Wylyn3D",
      contexts: ["image"],
      documentUrlPatterns: ["*://makerworld.com/*", "*://*.makerworld.com/*"]
    });
    chrome.contextMenus.create({
      id: MENU_PAGE,
      title: "Envoyer cette page MakerWorld vers Wylyn3D",
      contexts: ["page"],
      documentUrlPatterns: ["*://makerworld.com/*", "*://*.makerworld.com/*"]
    });
  });
}

chrome.runtime.onInstalled.addListener(createMenus);

// Migration v1.4.1 : remplace uniquement l'ancienne valeur par défaut.
// Toute adresse personnalisée par l'utilisateur est conservée.
chrome.runtime.onInstalled.addListener(async (details) => {
  if (details.reason !== "update") return;
  const data = await chrome.storage.local.get({ wylyn3dBaseUrl: LEGACY_DEFAULT_BASE_URL });
  if (data.wylyn3dBaseUrl === LEGACY_DEFAULT_BASE_URL) {
    await chrome.storage.local.set({ wylyn3dBaseUrl: DEFAULT_BASE_URL });
  }
});
chrome.runtime.onStartup.addListener(createMenus);
createMenus();

async function findExistingWylyn3dTab(currentMakerWorldTab, baseUrl) {
  // 1. Priorité à l'onglet parent s'il est bien Wylyn3D.
  if (Number.isInteger(currentMakerWorldTab?.openerTabId)) {
    try {
      const opener = await chrome.tabs.get(currentMakerWorldTab.openerTabId);
      if (isWylyn3dUrl(opener.url || "", baseUrl)) return opener;
    } catch (_) {}
  }

  // 2. Sinon, retrouver le dernier onglet Wylyn3D actif mémorisé.
  const stored = await chrome.storage.local.get({ [LAST_WYLYN3D_TAB_KEY]: null });
  const rememberedId = stored[LAST_WYLYN3D_TAB_KEY];
  if (Number.isInteger(rememberedId)) {
    try {
      const remembered = await chrome.tabs.get(rememberedId);
      if (isWylyn3dUrl(remembered.url || "", baseUrl)) return remembered;
    } catch (_) {}
  }

  // 3. Dernier recours : rechercher les onglets Wylyn3D déjà ouverts.
  const allTabs = await chrome.tabs.query({});
  const matches = allTabs
    .filter(tab => tab.id !== undefined && isWylyn3dUrl(tab.url || "", baseUrl))
    .sort((a, b) => (b.lastAccessed || 0) - (a.lastAccessed || 0));

  return matches[0] || null;
}

chrome.contextMenus.onClicked.addListener(async (info, tab) => {
  if (![MENU_LINK, MENU_IMAGE, MENU_PAGE].includes(info.menuItemId)) return;

  // Pour le menu "modèle", le lien cliqué est prioritaire.
  // Pour la page et l'image, on transmet toujours l'URL de la page MakerWorld.
  const pageUrl = [info.pageUrl, tab?.url].find(isMakerWorldUrl) || "";
  const linkUrl = isMakerWorldUrl(info.linkUrl) ? info.linkUrl : "";
  const makerWorldUrl = info.menuItemId === MENU_LINK ? (linkUrl || pageUrl) : pageUrl;

  if (!makerWorldUrl) {
    console.warn("Wylyn3D : aucune URL MakerWorld valide détectée", {
      menuItemId: info.menuItemId,
      pageUrl: info.pageUrl || null,
      tabUrl: tab?.url || null,
      linkUrl: info.linkUrl || null
    });
    return;
  }

  const baseUrl = await getBaseUrl();
  const target = new URL(baseUrl);
  target.searchParams.set("makerworld_url", makerWorldUrl);
  target.hash = "";
  const targetUrl = target.href;

  const existingWylyn3dTab = await findExistingWylyn3dTab(tab, baseUrl);

  if (existingWylyn3dTab?.id !== undefined) {
    // Wylyn3D est déjà ouvert : on conserve MakerWorld et on met à jour
    // l'onglet Wylyn3D existant, puis on revient dessus.
    await chrome.tabs.update(existingWylyn3dTab.id, { url: targetUrl, active: true });
    await chrome.storage.local.set({ [LAST_WYLYN3D_TAB_KEY]: existingWylyn3dTab.id });
    console.info("Wylyn3D : URL MakerWorld transmise à l'onglet existant", {
      tabId: existingWylyn3dTab.id,
      makerWorldUrl,
      targetUrl
    });
    return;
  }

  // Wylyn3D n'est pas ouvert : on crée un nouvel onglet sans fermer
  // ni remplacer MakerWorld, afin que l'utilisateur puisse y revenir.
  await chrome.tabs.create({ url: targetUrl, active: true });
  console.info("Wylyn3D : nouvel onglet créé, MakerWorld conservé", {
    makerWorldUrl,
    targetUrl
  });
});
