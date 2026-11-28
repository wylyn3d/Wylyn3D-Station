// WYLYN3D_HISTORY_PREFLIGHT_LABEL_V1
// WYLYN3D_PRINT_HISTORY_NATIVE_AMS_BACKUP_UI_V2_4_READONLY
// WYLYN3D_PRINT_HISTORY_END_SPOOL_POOL_UI_V2_3_READONLY
// WYLYN3D_PRINT_HISTORY_MANUAL_FILAMENT_CHOICE_UI_V2_2_READONLY
// WYLYN3D_PRINT_HISTORY_AMS_EXACT_PROFILE_UI_V2_1_READONLY
"use strict";

const API = "";

const WS_PROTOCOL =
  window.location.protocol === "https:"
    ? "wss"
    : "ws";

const WS_URL =
  `${WS_PROTOCOL}://${window.location.host}/ws`;

// Telemetrie U177 en lecture seule ; creation explicite, sans association NFC.
let lastLiveScale = null;
let lastLiveScaleReceivedMs = 0;

let websocket = null;
let messageTimer = null;

const $ = (id) => document.getElementById(id);

function normalizeList(data, keys = []) {
  if (Array.isArray(data)) {
    return data;
  }

  for (const key of keys) {
    if (Array.isArray(data?.[key])) {
      return data[key];
    }
  }

  return [];
}

function showMessage(text, type = "info") {
  const element = $("message");

  element.textContent = text;
  element.className = `message ${type}`;

  clearTimeout(messageTimer);

  messageTimer = setTimeout(() => {
    element.className = "message hidden";
  }, 6000);
}

async function request(path, options = {}) {
  const response = await fetch(
    `${API}${path}`,
    {
      headers: {
        "Content-Type": "application/json",
        ...(options.headers || {}),
      },
      ...options,
    }
  );

  let data = null;

  try {
    data = await response.json();
  }
  catch {
    data = null;
  }

  if (!response.ok) {
    throw new Error(
      data?.detail ||
      `Erreur HTTP ${response.status}`
    );
  }

  return data;
}

function setBadge(element, text, type) {
  element.textContent = text;
  element.className = `badge ${type}`;
}

function formatWeight(value) {
  if (value === null || value === undefined) {
    return "—";
  }

  return Number(value).toLocaleString(
    "fr-FR",
    {
      minimumFractionDigits: 0,
      maximumFractionDigits: 1,
    }
  );
}

// W3 1.8.79: l'horloge locale complete le TTL serveur pour eviter un
// affichage fige lorsque la socket ou le reseau sont interrompus.
function renderLiveScale(data) {
  const badge = $("liveScaleBadge");
  const weight = $("liveScaleWeight");
  const details = $("liveScaleDetails");
  const elapsed = lastLiveScaleReceivedMs
    ? (Date.now() - lastLiveScaleReceivedMs) / 1000
    : Infinity;
  const tooOld = !data?.fresh || elapsed + Number(data?.age_s || 0) > 6;
  const ready = !tooOld && data?.valid && data?.weight_g !== null
    && data?.weight_g !== undefined;
  weight.textContent = ready ? formatWeight(data.weight_g) : "—";
  if (tooOld) {
    setBadge(badge, "Hors ligne / ancien", "warning");
    details.textContent = "Aucune mesure récente du Waveshare.";
  } else if (!ready) {
    setBadge(badge, "Non disponible", "warning");
    details.textContent = "Capteur en attente de tare, calibration ou mesure valide.";
  } else if (data.stable) {
    setBadge(badge, "Stable", "success");
    details.textContent = "U177 · mesure confirmée · mise à jour en direct";
  } else {
    setBadge(badge, "Instable", "warning");
    details.textContent = "U177 · poids en cours de stabilisation";
  }
}

function acceptLiveScale(data) {
  lastLiveScale = data;
  lastLiveScaleReceivedMs = Date.now();
  renderLiveScale(data);
  if ($("quickSpoolForm")) updateQuickCreatePreview();
}

async function refreshLiveScale() {
  try {
    acceptLiveScale(await request("/api/station/scale/live"));
  } catch (_) {
    // On ne garde jamais un ancien poids si la requete echoue.
    lastLiveScale = null;
    lastLiveScaleReceivedMs = 0;
    renderLiveScale(null);
  }
}

async function refreshHealth() {
  try {
    const health = await request("/api/health");

    setBadge(
      $("bridgeStatus"),
      "Passerelle connectée",
      "success"
    );

    if (health.bambuddy === "ok") {
      setBadge(
        $("bambuddyStatus"),
        "Bambuddy connecté",
        "success"
      );
    }
    else {
      setBadge(
        $("bambuddyStatus"),
        "Bambuddy indisponible",
        "danger"
      );
    }
  }
  catch (error) {
    setBadge(
      $("bridgeStatus"),
      "Passerelle hors ligne",
      "danger"
    );

    setBadge(
      $("bambuddyStatus"),
      "Bambuddy inconnu",
      "warning"
    );
  }
}

function escapeHtml(value) {
  return String(value)
    .replaceAll("&", "&amp;")
    .replaceAll("<", "&lt;")
    .replaceAll(">", "&gt;")
    .replaceAll('"', "&quot;")
    .replaceAll("'", "&#039;");
}

function translateQueueStatus(value) {
  const statuses = {
    completed: "terminée",
    cancelled: "annulée",
    failed: "échouée",
    pending: "en attente",
    prepared: "préparée",
    running: "en cours",
    printing: "en cours",
    scheduled: "planifiée",
    paused: "en pause",
  };

  return statuses[value] || value || "inconnu";
}


function translateMaterial(value) {
  if (!value || value === "UNKNOWN") {
    return "À compléter";
  }

  return value;
}


async function refreshQueue() {
  const container = $("queueList");

  container.innerHTML =
    '<div class="empty">Chargement…</div>';

  try {
    const data = await request(
      "/api/bambuddy/queue"
    );

    const items = normalizeList(
      data,
      ["items", "queue", "results"]
    );

    if (!items.length) {
      container.innerHTML =
        '<div class="empty">' +
        'Aucun travail dans la file.' +
        '</div>';

      return;
    }

    container.innerHTML = items
      .map((item) => {
        const name =
          item.archive_name ||
          item.name ||
          item.subtask_name ||
          `Travail #${item.id}`;

        const status =
          translateQueueStatus(item.status);

        const printer =
          item.printer_name || "—";

        const grams =
          Number(
            item.filament_used_grams || 0
          );

        return `
          <div class="queue-item">
            <div>
              <strong>
                ${escapeHtml(name)}
              </strong>

              <div class="queue-meta">
                #${escapeHtml(item.id)} ·
                ${escapeHtml(status)} ·
                ${escapeHtml(printer)}
              </div>
            </div>

            <div class="queue-weight">
              ${formatWeight(grams)} g
            </div>
          </div>
        `;
      })
      .join("");
  }
  catch (error) {
    container.innerHTML =
      '<div class="empty">' +
      escapeHtml(error.message) +
      '</div>';
  }
}

function connectWebSocket() {
  if (
    websocket &&
    websocket.readyState <= 1
  ) {
    return;
  }

  websocket = new WebSocket(WS_URL);

  websocket.addEventListener(
    "open",
    () => {
      websocket.send("browser-connected");

      setBadge(
        $("bridgeStatus"),
        "Passerelle connectée",
        "success"
      );
    }
  );

  websocket.addEventListener(
    "message",
    (event) => {
      const message = JSON.parse(event.data);

      if (message.event === "scale_live") {
        acceptLiveScale(message.data);
      }
    }
  );

  websocket.addEventListener(
    "close",
    () => {
      setBadge(
        $("bridgeStatus"),
        "Reconnexion…",
        "warning"
      );

      setTimeout(connectWebSocket, 2500);
    }
  );

  websocket.addEventListener(
    "error",
    () => {
      websocket.close();
    }
  );
}

setInterval(() => {
  if (
    websocket?.readyState ===
    WebSocket.OPEN
  ) {
    websocket.send("ping");
  }
}, 25000);

// Le WebSocket fournit l'affichage instantane ; le GET permet une reprise
// apres ouverture d'onglet, expiration TTL ou perte de la connexion socket.
setInterval(refreshLiveScale, 2500);
setInterval(() => renderLiveScale(lastLiveScale), 1000);
refreshLiveScale();

refreshHealth();
refreshQueue();
connectWebSocket();

setInterval(refreshHealth, 30000);


function optionalText(id) {
  const value = $(id).value.trim();
  return value || null;
}


function getSafeLiveGross() {
  // Mesure affichee = informative. Son utilisation pour creer une fiche
  // requiert une action explicite et une mesure reelle fraiche/stable.
  const elapsed = lastLiveScaleReceivedMs
    ? (Date.now() - lastLiveScaleReceivedMs) / 1000 : Infinity;
  const d = lastLiveScale;
  if (!d?.fresh || !d.valid || !d.stable ||
      !Number.isFinite(Number(d.weight_g)) ||
      d.weight_g === null || d.weight_g === undefined ||
      Number(d.weight_g) < 0 || elapsed + Number(d.age_s || 0) >= 6) {
    return null;
  }
  return Number(d.weight_g);
}

function updateQuickCreatePreview() {
  const useLive = $("createUseStationWeight").checked;
  $("manualGrossLabel").classList.toggle("hidden-field", useLive);
  const live = getSafeLiveGross();
  const gross = useLive ? live : $("createGross").value === ""
    ? null : Number($("createGross").value);
  const nominal = Math.max(0, Number($("createNominal").value) || 0);
  const core = Math.max(0, Number($("createCore").value) || 0);
  const remaining = gross === null ? null : Math.min(nominal, Math.max(0, gross - core));
  $("previewGross").textContent = gross === null ? "Non pesée" : `${formatWeight(gross)} g`;
  $("previewRemaining").textContent = remaining === null ? "Non calculé" : `${formatWeight(remaining)} g`;
  $("previewUsed").textContent = remaining === null ? "Non calculé" : `${formatWeight(Math.max(0, nominal - remaining))} g`;
  setBadge($("createStatus"), useLive && live === null ? "U177 indisponible / instable" : "Prête",
    useLive && live === null ? "warning" : "success");
}

function normalizeColorForApi(value) {
  let hex = String(value || "")
    .trim()
    .replace(/^#/, "");

  if (!hex) {
    return null;
  }

  if (!/^[0-9a-fA-F]{6}([0-9a-fA-F]{2})?$/.test(hex)) {
    throw new Error(
      "Le code couleur doit être au format #RRGGBB."
    );
  }

  if (hex.length === 6) {
    hex += "FF";
  }

  return hex.toUpperCase();
}


function syncPickerFromHex() {
  const raw = $("createHex").value
    .trim()
    .replace(/^#/, "");

  if (/^[0-9a-fA-F]{6}$/.test(raw)) {
    $("createColorPicker").value =
      `#${raw.toLowerCase()}`;
  }
}


function syncHexFromPicker() {
  $("createHex").value =
    $("createColorPicker").value.toUpperCase();
}


async function quickCreateSpool(event) {
  event.preventDefault();

  const useStation = $("createUseStationWeight").checked;
  const measuredGross = useStation ? getSafeLiveGross() :
    $("createGross").value === "" ? null : Number($("createGross").value);
  if (useStation && measuredGross === null) {
    showMessage("Mesure U177 indisponible, instable ou trop ancienne.", "error");
    return;
  }
  const core = Number($("createCore").value);
  if (measuredGross !== null && (!Number.isFinite(measuredGross) || measuredGross < core)) {
    showMessage("Le poids brut doit être supérieur ou égal à la tare.", "error");
    return;
  }
  if (!window.confirm(
    `Créer une nouvelle fiche Bambuddy sans tags NFC ?\n\nPoids brut : ${measuredGross === null ? "non renseigné" : formatWeight(measuredGross) + " g"}\n\nLes tags seront associés séparément sur le Waveshare.`
  )) return;

  const button = $("createSpoolButton");

  button.disabled = true;
  button.textContent = "Création en cours…";

  setBadge(
    $("createStatus"),
    "Création…",
    "warning"
  );

  try {
    const body = {
      material:
        optionalText("createMaterial"),

      subtype:
        optionalText("createSubtype"),

      brand:
        optionalText("createBrand"),

      color_name:
        optionalText("createColor"),

      rgba:
        normalizeColorForApi(
          $("createHex").value
        ),

      label_weight:
        Number($("createNominal").value),

      core_weight:
        Number($("createCore").value),

      // Ne JAMAIS utiliser station_state, qui garde une simulation historique.
      use_station_weight: false,
      associate_detected_tags: false,
      queue_nfc_write: false,
      gross_weight_g: measuredGross,

      slicer_filament_name:
        optionalText("createSlicerProfile"),

      storage_location:
        optionalText("createStorage") || "Stock",

      note:
        optionalText("createNote"),

      tag_type: "NTAG215",
    };

    // W3_P23B_WEB_DESTINATIONS_20261025 : Stock si champ vide.
    body.storage_location = String(body.storage_location || "").trim() || "Stock";

    // R16: discover the server-side R15 flag. When inactive, the entire
    // historical prepare/weigh workflow remains untouched.
    const r16Enabled = await window.W3R16Guard.capability();
    let result;
    if (r16Enabled) {
      if (measuredGross !== null) {
        throw new Error("R16 LAB : pesee manuelle ou U177 indisponible dans ce mode. Choisir une creation sans poids.");
      }
      result = await window.W3R16Guard.guardedCreate(body, (key) => request(
        "/api/spools/quick-create",
        {
          method: "POST",
          headers: {"Content-Type": "application/json", "X-W3-Create-Key": key},
          body: JSON.stringify(body),
        }
      ));
    } else {
      result = await request(
        // W3_P22_WEB_STATES_20261025 : registre P21D pour les bobines Web sans pesee.
        measuredGross === null ? "/api/web/spools/prepare" : "/api/spools/quick-create",
        {
          method: "POST",
          body: JSON.stringify(body),
        }
      );
    }

    const spoolId = Number(result.spool_id ?? result.spool?.id);

    const remaining =
      result.calculation.remaining_g;

    showMessage(
      (
        `Bobine #${spoolId} créée` +
        (
          remaining === null
            ? ". À peser sur le Waveshare avant encodage NFC (poids réel inconnu)."
            : ` avec ${formatWeight(remaining)} g restants.`
        )
      ),
      "success"
    );

    setBadge(
      $("createStatus"),
      remaining === null ? `Bobine #${spoolId} · À peser` : `Bobine #${spoolId} créée`,
      "success"
    );

    window.dispatchEvent(new Event("wylyn3d:spools-changed"));
    window.dispatchEvent(new CustomEvent("wylyn3d:p23b:created", {detail:{spoolId}}));
    window.dispatchEvent(new CustomEvent("w3:spool-created", {detail: {spoolId}}));

    // Conserver les valeurs utiles,
    // mais vider les champs descriptifs.
    $("createMaterial").value = "";
    $("createSubtype").value = "";
    $("createBrand").value = "";
    $("createColor").value = "";
    $("createHex").value = "";
    $("createColorPicker").value = "#808080";
    $("createSlicerProfile").value = "";
    $("createStorage").value = "";
    $("createNote").value = "";

    updateQuickCreatePreview();
  }
  catch (error) {
    const unresolved = error instanceof window.W3R16Guard.PendingCreateError;
    setBadge(
      $("createStatus"),
      unresolved ? "Création incertaine — contrôle requis" : "Création refusée",
      "danger"
    );
    if (unresolved) {
      // Fail-closed in this tab; localStorage also blocks reloads and other tabs.
      button.dataset.r16Blocked = "true";
    }
    showMessage(error.message, "error");
  }
  finally {
    updateR16CreateControls();
  }
}


$("quickSpoolForm").addEventListener(
  "submit",
  quickCreateSpool
);

// Persist success tombstones and ambiguous attempts across tab reloads.
function updateR16CreateControls() {
  const button = $("createSpoolButton");
  const fresh = $("r16NewCreationButton");
  let state = "blocked";
  try { state = window.W3R16Guard.status(); }
  catch (_) { state = "blocked"; }
  button.disabled = state !== "ready";
  if (state === "confirmed") {
    button.textContent = "Bobine créée — nouvelle action requise";
    setBadge($("createStatus"), "Création confirmée", "success");
  } else if (state === "blocked") {
    button.textContent = "Création suspendue — contrôle requis";
    setBadge($("createStatus"), "Création incertaine — contrôle requis", "danger");
  } else {
    button.textContent = "Créer la bobine dans Bambuddy";
  }
  if (fresh) fresh.hidden = state !== "confirmed";
}

const r16NewCreationButton = document.createElement("button");
r16NewCreationButton.type = "button";
r16NewCreationButton.id = "r16NewCreationButton";
r16NewCreationButton.textContent = "Nouvelle création (bobine précédente confirmée)";
r16NewCreationButton.hidden = true;
$("createSpoolButton").insertAdjacentElement("afterend", r16NewCreationButton);
r16NewCreationButton.addEventListener("click", async () => {
  if (!window.confirm("La bobine précédente est confirmée dans Bambuddy. Démarrer une nouvelle création distincte ?")) return;
  try {
    await window.W3R16Guard.newCreation();
    setBadge($("createStatus"), "Prête pour une nouvelle fiche", "neutral");
  } catch (error) {
    showMessage(error.message, "error");
  }
  updateR16CreateControls();
});
updateR16CreateControls();

[
  "createNominal",
  "createCore",
  "createGross",
  "createUseStationWeight",
].forEach((id) => {
  $(id).addEventListener(
    "input",
    updateQuickCreatePreview
  );

  $(id).addEventListener(
    "change",
    updateQuickCreatePreview
  );
});

$("createColorPicker").addEventListener(
  "input",
  syncHexFromPicker
);

$("createHex").addEventListener(
  "input",
  syncPickerFromHex
);

$("createHex").addEventListener(
  "blur",
  () => {
    const value = $("createHex").value.trim();

    if (!value) {
      return;
    }

    try {
      const rgba = normalizeColorForApi(value);

      $("createHex").value =
        `#${rgba.slice(0, 6)}`;

      syncPickerFromHex();
    }
    catch (error) {
      showMessage(
        error.message,
        "error"
      );
    }
  }
);

updateQuickCreatePreview();


// ============================================================
// WYLYN3D_MOBILE_MAKERWORLD_UI_V1
// ============================================================

function mwEscapeHtml(value) {
  return String(value ?? "")
    .replaceAll("&", "&amp;")
    .replaceAll("<", "&lt;")
    .replaceAll(">", "&gt;")
    .replaceAll('"', "&quot;")
    .replaceAll("'", "&#039;");
}

function mwPickText(object, keys) {
  if (!object || typeof object !== "object") {
    return "";
  }

  for (const key of keys) {
    const value = object[key];

    if (
      typeof value === "string" &&
      value.trim()
    ) {
      return value.trim();
    }
  }

  return "";
}

function mwSetStatus(text, type) {
  const element = $("makerworldStatus");

  if (!element) {
    return;
  }

  element.textContent = text;
  element.className =
    `mw-status mw-status-${type}`;
}

function mwRenderPipelines(data) {
  const element = $("makerworldPipelines");

  if (!element) {
    return;
  }

  const pipelines = normalizeList(
    data,
    ["pipelines"]
  );

  if (!pipelines.length) {
    element.innerHTML =
      '<p class="mw-muted">Aucun pipeline configuré.</p>';
    return;
  }

  element.innerHTML = pipelines
    .map((pipeline) => {
      const name = mwEscapeHtml(
        pipeline.name || `Pipeline #${pipeline.id}`
      );

      const bed = mwEscapeHtml(
        pipeline.bed_type || "Plateau non précisé"
      );

      return `
        <div class="mw-list-item">
          <strong>${name}</strong>
          <span>${bed}</span>
        </div>
      `;
    })
    .join("");
}

function mwRenderRecentImports(data) {
  const element = $("makerworldRecentImports");

  if (!element) {
    return;
  }

  const imports = normalizeList(
    data,
    ["imports", "items", "results"]
  );

  if (!imports.length) {
    element.innerHTML =
      '<p class="mw-muted">Aucun import récent.</p>';
    return;
  }

  element.innerHTML = imports
    .slice(0, 5)
    .map((item) => {
      const filename = mwEscapeHtml(
        item.filename || "Fichier sans nom"
      );

      const date = item.created_at
        ? new Date(item.created_at).toLocaleString(
            "fr-FR"
          )
        : "Date inconnue";

      return `
        <div class="mw-list-item">
          <strong>${filename}</strong>
          <span>${mwEscapeHtml(date)}</span>
        </div>
      `;
    })
    .join("");
}


// ============================================================================
// WYLYN3D_MODEL_THUMBNAIL_V1
// ============================================================================

function mwSetResolvedModelThumbnail(fileId) {
  const numericFileId = Number(fileId);

  if (
    !Number.isInteger(numericFileId) ||
    numericFileId <= 0
  ) {
    return false;
  }

  const element = $("makerworldResult");

  if (!element) {
    return false;
  }

  let box = element.querySelector(
    ".mw-model-thumbnail"
  );

  if (!box) {
    box = document.createElement("div");
    box.className = "mw-model-thumbnail";

    const title = element.querySelector(
      ".mw-result-title"
    );

    if (title) {
      title.insertAdjacentElement(
        "afterend",
        box
      );
    }
    else {
      element.prepend(box);
    }
  }

  box.dataset.libraryFileId =
    String(numericFileId);

  box.innerHTML = `
    <img
      src="/api/mobile/makerworld/library/${numericFileId}/thumbnail"
      alt="Aperçu du modèle"
      loading="eager"
      decoding="async"
    >
  `;

  const image = box.querySelector("img");

  image?.addEventListener(
    "error",
    () => {
      box.remove();
    },
    {
      once: true,
    }
  );

  return true;
}

window.wylynSetModelThumbnail =
  mwSetResolvedModelThumbnail;


// ============================================================================
// WYLYN3D_MODEL_COVER_V1_1
//
// Image principale : cover JPG de l'instance MakerWorld.
// Miniature Bambuddy : fallback uniquement.
// ============================================================================

function mwSetResolvedModelCover(
  coverUrl,
  fallbackFileId = null
) {
  if (
    typeof coverUrl !== "string" ||
    !coverUrl.trim()
  ) {
    return false;
  }

  let parsed;

  try {
    parsed = new URL(
      coverUrl.trim()
    );
  }
  catch (_) {
    return false;
  }

  /*
   * On n'accepte volontairement que le CDN MakerWorld
   * observé dans les réponses resolve.
   */
  if (
    parsed.protocol !== "https:" ||
    parsed.hostname !==
      "makerworld.bblmw.com"
  ) {
    return false;
  }

  const element = $("makerworldResult");

  if (!element) {
    return false;
  }

  let box = element.querySelector(
    ".mw-model-thumbnail"
  );

  if (!box) {
    box = document.createElement("div");
    box.className = "mw-model-thumbnail";

    const title = element.querySelector(
      ".mw-result-title"
    );

    if (title) {
      title.insertAdjacentElement(
        "afterend",
        box
      );
    }
    else {
      element.prepend(box);
    }
  }

  const image =
    document.createElement("img");

  image.alt = "Aperçu du modèle";
  image.loading = "eager";
  image.decoding = "async";

  image.addEventListener(
    "error",
    () => {
      box.remove();

      const numericFallback =
        Number(fallbackFileId);

      if (
        Number.isInteger(
          numericFallback
        ) &&
        numericFallback > 0
      ) {
        mwSetResolvedModelThumbnail(
          numericFallback
        );
      }
    },
    {
      once: true,
    }
  );

  image.src = parsed.href;

  box.dataset.source =
    "makerworld-instance-cover";

  box.replaceChildren(image);

  return true;
}

window.wylynSetModelCover =
  mwSetResolvedModelCover;


function mwRenderResolvedModel(data) {
  const element = $("makerworldResult");

  if (!element) {
    return;
  }

  const design = data?.design || {};

  const title =
    mwPickText(
      design,
      [
        "title",
        "name",
        "modelName",
        "model_name",
      ]
    ) ||
    `Modèle MakerWorld #${data?.model_id ?? "?"}`;

  const instances = Array.isArray(data?.instances)
    ? data.instances
    : [];

  const imported = Array.isArray(
    data?.already_imported_library_ids
  )
    ? data.already_imported_library_ids
    : [];

  const profileText =
    data?.profile_id !== null &&
    data?.profile_id !== undefined
      ? `Profil demandé : #${data.profile_id}`
      : "Aucun profil précis dans le lien";

  let details = JSON.stringify(
    data,
    null,
    2
  );

  if (details.length > 12000) {
    details =
      details.slice(0, 12000) +
      "\n\n… résultat tronqué dans l’affichage";
  }

  element.innerHTML = `
    <div class="mw-result-title">
      ${mwEscapeHtml(title)}
    </div>

    <div class="mw-result-facts">
      <span>
        Modèle #${mwEscapeHtml(data?.model_id)}
      </span>

      <span>
        ${mwEscapeHtml(profileText)}
      </span>

      <span>
        ${instances.length} profil(s) disponible(s)
      </span>

      <span>
        ${imported.length} fichier(s) déjà importé(s)
      </span>
    </div>

    <details class="mw-details">
      <summary>
        Voir les données techniques
      </summary>

      <pre>${mwEscapeHtml(details)}</pre>
    </details>
  `;

  element.classList.remove("mw-hidden");

  const thumbnailFileId = imported
    .map((value) => Number(value))
    .find(
      (value) =>
        Number.isInteger(value) &&
        value > 0
    );

  /*
   * WYLYN3D_MODEL_COVER_V1_1
   *
   * Priorité :
   * 1. profil explicitement demandé par le lien ;
   * 2. première instance disposant d'un cover ;
   * 3. miniature Bambuddy d'un fichier déjà importé.
   */

  const requestedProfileId =
    Number(data?.profile_id);

  const instanceHasCover = (instance) =>
    Boolean(
      instance &&
      typeof instance === "object" &&
      typeof instance.cover === "string" &&
      instance.cover.trim()
    );

  let coverInstance = null;

  if (
    Number.isInteger(
      requestedProfileId
    ) &&
    requestedProfileId > 0
  ) {
    coverInstance = instances.find(
      (instance) =>
        Number(instance?.profileId) ===
          requestedProfileId &&
        instanceHasCover(instance)
    ) || null;
  }

  if (!coverInstance) {
    coverInstance =
      instances.find(
        instanceHasCover
      ) || null;
  }

  const coverUrl =
    coverInstance?.cover?.trim() || "";

  if (coverUrl) {
    const coverInstalled =
      mwSetResolvedModelCover(
        coverUrl,
        thumbnailFileId || null
      );

    if (
      !coverInstalled &&
      thumbnailFileId
    ) {
      mwSetResolvedModelThumbnail(
        thumbnailFileId
      );
    }
  }
  else if (thumbnailFileId) {
    mwSetResolvedModelThumbnail(
      thumbnailFileId
    );
  }
}

async function mwLoadDashboard() {
  const [
    statusResult,
    pipelinesResult,
    importsResult,
  ] = await Promise.allSettled([
    request("/api/mobile/makerworld/status"),
    request("/api/mobile/pipelines"),
    request(
      "/api/mobile/makerworld/recent-imports?limit=5"
    ),
  ]);

  if (statusResult.status === "fulfilled") {
    const status = statusResult.value;

    if (
      status.can_download &&
      !status.sign_in_expired
    ) {
      mwSetStatus("Connecté", "success");
    }
    else if (status.sign_in_expired) {
      mwSetStatus("Connexion expirée", "error");
    }
    else {
      mwSetStatus("Non connecté", "warning");
    }
  }
  else {
    mwSetStatus("Indisponible", "error");
  }

  if (pipelinesResult.status === "fulfilled") {
    mwRenderPipelines(pipelinesResult.value);
  }
  else {
    $("makerworldPipelines").innerHTML =
      '<p class="mw-error-text">Impossible de charger les pipelines.</p>';
  }

  if (importsResult.status === "fulfilled") {
    mwRenderRecentImports(importsResult.value);
  }
  else {
    $("makerworldRecentImports").innerHTML =
      '<p class="mw-error-text">Impossible de charger les imports.</p>';
  }
}

async function mwResolveCurrentUrl() {
  const input = $("makerworldUrl");
  const button = $("makerworldResolveButton");
  const url = input?.value?.trim() || "";

  if (!url) {
    showMessage(
      "Colle d’abord un lien MakerWorld.",
      "error"
    );
    input?.focus();
    return;
  }

  button.disabled = true;
  button.textContent = "Analyse…";

  try {
    const result = await request(
      "/api/mobile/makerworld/resolve",
      {
        method: "POST",
        body: JSON.stringify({
          url,
        }),
      }
    );

    mwRenderResolvedModel(result);

    showMessage(
      "Lien MakerWorld analysé.",
      "success"
    );
  }
  catch (error) {
    showMessage(
      error.message,
      "error"
    );
  }
  finally {
    button.disabled = false;
    button.textContent = "Analyser";
  }
}


// ============================================================================
// WYLYN3D_PRINT_HISTORY_READONLY_UI_V1_0_1
// WYLYN3D_PRINT_HISTORY_AMS_PREFLIGHT_UI_V2_READONLY
// ============================================================================
const HISTORY_PAGE_SIZE = 12;
let historyOffset = 0;
let historyQuery = "";
let historyFavoritesOnly = false;
let historyLoading = false;
let historySearchTimer = null;

function historyFormatDuration(seconds) {
  const value = Number(seconds || 0);
  if (!Number.isFinite(value) || value <= 0) return "—";
  const hours = Math.floor(value / 3600);
  const minutes = Math.round((value % 3600) / 60);
  return hours > 0 ? `${hours} h ${String(minutes).padStart(2, "0")}` : `${Math.max(1, minutes)} min`;
}

function historyFormatDate(value) {
  if (!value) return "—";
  const date = new Date(value);
  if (Number.isNaN(date.getTime())) return "—";
  return date.toLocaleString("fr-FR", {day:"2-digit", month:"2-digit", year:"numeric", hour:"2-digit", minute:"2-digit"});
}

function historyStatus(value) {
  const statuses = {completed:"Terminée", failed:"Échouée", cancelled:"Annulée", archived:"Archivée", printing:"En cours", pending:"En attente"};
  return statuses[String(value || "").toLowerCase()] || value || "Inconnu";
}

function historyStatusClass(value) {
  const status = String(value || "").toLowerCase();
  if (status === "completed") return "ok";
  if (status === "failed") return "bad";
  if (status === "cancelled") return "warn";
  return "neutral";
}

function historyCardHtml(item) {
  const thumb = item.thumbnail_url
    ? `<img loading="lazy" src="${escapeHtml(item.thumbnail_url)}" alt="">`
    : `<div class="history-thumb-placeholder">3MF</div>`;
  const grams = Number(item.filament_used_grams || 0);
  const runs = Number(item.run_count || 0);
  const date = item.last_run_at || item.completed_at || item.created_at;
  return `
    <button type="button" class="history-item" data-history-id="${Number(item.id)}">
      <div class="history-thumb">${thumb}${item.is_favorite ? '<span class="history-star">★</span>' : ""}</div>
      <div class="history-item-body">
        <div class="history-item-topline">
          <span class="history-state ${historyStatusClass(item.status)}">${escapeHtml(historyStatus(item.status))}</span>
          <span>${escapeHtml(historyFormatDuration(item.print_time_seconds))}</span>
        </div>
        <strong class="history-item-title">${escapeHtml(item.print_name || `Archive #${item.id}`)}</strong>
        <div class="history-item-meta">
          <span>${escapeHtml(item.filament_type || "—")}</span>
          <span>${grams > 0 ? `${formatWeight(grams)} g` : "poids —"}</span>
          <span>${runs > 0 ? `${runs} print${runs > 1 ? "s" : ""}` : "archive"}</span>
        </div>
        <div class="history-item-date">${escapeHtml(historyFormatDate(date))}</div>
      </div>
    </button>`;
}

async function historyLoad({reset=false}={}) {
  if (historyLoading) return;
  const grid = $("historyGrid"), summary = $("historySummary"), more = $("historyLoadMore");
  if (!grid || !summary || !more) return;
  historyLoading = true;
  if (reset) { historyOffset = 0; grid.innerHTML = '<div class="history-empty">Chargement…</div>'; }
  more.hidden = true;
  try {
    const params = new URLSearchParams({limit:String(HISTORY_PAGE_SIZE), offset:String(historyOffset), favorites_only:historyFavoritesOnly ? "true" : "false"});
    if (historyQuery) params.set("q", historyQuery);
    const data = await request(`/api/prints/history?${params.toString()}`);
    const items = normalizeList(data, ["items"]);
    if (reset) grid.innerHTML = "";
    if (!items.length && historyOffset === 0) {
      grid.innerHTML = `<div class="history-empty">${historyFavoritesOnly ? "Aucun favori trouvé." : "Aucune archive trouvée."}</div>`;
    } else {
      grid.insertAdjacentHTML("beforeend", items.map(historyCardHtml).join(""));
    }
    historyOffset += items.length;
    more.hidden = !Boolean(data?.has_more);
    const total = Number(data?.filtered_total || historyOffset);
    summary.textContent = historyFavoritesOnly ? `${total} favori${total > 1 ? "s" : ""}` : `${total} archive${total > 1 ? "s" : ""}`;
  } catch (error) {
    if (reset) grid.innerHTML = `<div class="history-empty history-error">${escapeHtml(error.message)}</div>`;
    summary.textContent = "Historique indisponible";
    showMessage(error.message, "error");
  } finally { historyLoading = false; }
}

function historyOpenModal() {
  const modal = $("historyModal"); if (!modal) return;
  modal.classList.add("open"); modal.setAttribute("aria-hidden", "false"); document.body.classList.add("history-modal-open");
}
function historyCloseModal() {
  const modal = $("historyModal"); if (!modal) return;
  modal.classList.remove("open"); modal.setAttribute("aria-hidden", "true"); document.body.classList.remove("history-modal-open");
}

function historyRunHtml(run) {
  const grams = Number(run.filament_used_grams || 0);
  return `<div class="history-run">
    <span class="history-state ${historyStatusClass(run.status)}">${escapeHtml(historyStatus(run.status))}</span>
    <span>${escapeHtml(historyFormatDate(run.started_at || run.created_at))}</span>
    <span>${escapeHtml(historyFormatDuration(run.duration_seconds))}</span>
    <span>${grams > 0 ? `${formatWeight(grams)} g` : "—"}</span>
  </div>`;
}

async function historyShowDetail(archiveId) {
  const content = $("historyDialogContent"); if (!content) return;
  historyOpenModal(); content.innerHTML = '<div class="history-dialog-loading">Chargement…</div>';
  try {
    const data = await request(`/api/prints/history/${archiveId}`);
    const archive = data?.archive || {}, card = data?.card || {}, runs = normalizeList(data?.runs || [], ["items"]);
    const resolvedPlateId = archive.plate_id ?? data?.resolved_plate_id ?? card.plate_id ?? null;
    const grams = Number(archive.filament_used_grams || 0);
    const thumb = card.thumbnail_url ? `<img class="history-detail-image" src="${escapeHtml(card.thumbnail_url)}" alt="">` : '<div class="history-detail-placeholder">3MF</div>';
    content.innerHTML = `
      <div class="history-detail-head">
        <div class="history-detail-media">${thumb}</div>
        <div class="history-detail-title-block">
          <span class="history-state ${historyStatusClass(archive.status)}">${escapeHtml(historyStatus(archive.status))}</span>
          <h2 id="historyDialogTitle">${escapeHtml(archive.print_name || archive.filename || `Archive #${archiveId}`)}</h2>
          <p>${escapeHtml(archive.filename || "")}</p>
        </div>
      </div>
      <div class="history-facts">
        <div><span>Matériau</span><strong>${escapeHtml(archive.filament_type || "—")}</strong></div>
        <div><span>Poids estimé</span><strong>${grams > 0 ? `${formatWeight(grams)} g` : "—"}</strong></div>
        <div><span>Durée estimée</span><strong>${escapeHtml(historyFormatDuration(archive.print_time_seconds))}</strong></div>
        <div><span>Couche</span><strong>${archive.layer_height ? `${escapeHtml(archive.layer_height)} mm` : "—"}</strong></div>
        <div><span>Buse</span><strong>${archive.nozzle_diameter ? `Ø ${escapeHtml(archive.nozzle_diameter)} mm` : "—"}</strong></div>
        <div><span>Plateau</span><strong>${escapeHtml(archive.bed_type || "—")}</strong></div>
        <div><span>Modèle</span><strong>${escapeHtml(archive.sliced_for_model || "—")}</strong></div>
        <div><span>Plate</span><strong>${resolvedPlateId ?? "—"}</strong></div>
      </div>
      <section class="history-runs-section"><h3>Passages en impression</h3><div class="history-runs">${runs.length ? runs.map(historyRunHtml).join("") : '<div class="history-empty compact">Aucun run enregistré.</div>'}</div></section>
      <section class="history-preflight-section">
        <div class="history-preflight-head"><div><h3>Analyse de compatibilité — lecture seule</h3><p>Lecture seule : aucune file et aucune impression ne seront créées.</p></div>
          <button type="button" class="history-preflight-button" data-history-preflight="${Number(archiveId)}">Vérifier</button>
        </div>
        <div id="historyPreflightResult" class="history-preflight-result">Non vérifié.</div>
      </section>
      <div class="history-dialog-actions"><button type="button" class="history-relaunch-disabled" disabled>RELANCER — verrouillé</button></div>`;
  } catch (error) { content.innerHTML = `<div class="history-dialog-error">${escapeHtml(error.message)}</div>`; }
}

function historyCheckRow(label, ok, detail="") {
  return `<div class="history-check ${ok ? "pass" : "fail"}"><span>${ok ? "✓" : "!"}</span><div><strong>${escapeHtml(label)}</strong>${detail ? `<small>${escapeHtml(detail)}</small>` : ""}</div></div>`;
}

function historyWarnRow(label, detail="") {
  return `<div class="history-check warn"><span>!</span><div><strong>${escapeHtml(label)}</strong>${detail ? `<small>${escapeHtml(detail)}</small>` : ""}</div></div>`;
}

function historyNormMaterial(value) {
  return String(value || "").trim().toUpperCase().replace(/\s+/g, " ");
}

function historyNormHex(value) {
  const raw = String(value || "").replace(/[^0-9a-f]/gi, "").toUpperCase();
  return raw.length >= 6 ? `#${raw.slice(0, 6)}` : "";
}

function historyAmsSlotNumber(slot) {
  const direct = slot?.display_number ?? slot?.physical_slot;
  if (direct !== null && direct !== undefined && direct !== "") return direct;
  const tray = Number(slot?.global_tray_id);
  return Number.isFinite(tray) ? tray + 1 : "—";
}

function historyAmsRemaining(slot) {
  const value = Number(slot?.remaining_g);
  return Number.isFinite(value) ? Math.max(0, value) : null;
}

function historyAmsMappingValue(slot) {
  const direct = Number(slot?.global_tray_id);
  if (Number.isInteger(direct)) return direct;
  const fallback = Number(slot?.mapping_value);
  return Number.isInteger(fallback) ? fallback : null;
}

function historyBuildAmsMatches(filaments, slots) {
  const usedPhysical = new Set();
  const matches = [];

  for (const requirement of filaments) {
    const requiredMaterial = historyNormMaterial(requirement?.type || requirement?.material);
    const requiredColor = historyNormHex(requirement?.color || requirement?.rgba);
    const needed = Math.max(0, Number(requirement?.used_grams || 0));
    const comfortExtra = needed > 0 ? Math.max(5, needed * 0.10) : 0;
    const comfortTarget = needed + comfortExtra;

    const ranked = slots
      .map((slot, index) => {
        const key = historyAmsMappingValue(slot) ?? `idx-${index}`;
        const material = historyNormMaterial(slot?.material);
        const remaining = historyAmsRemaining(slot);
        const slotHex = historyNormHex(slot?.rgba || slot?.color || slot?.color_hex);
        const materialOk = Boolean(requiredMaterial && material && requiredMaterial === material);
        const colorKnown = Boolean(requiredColor && slotHex);
        const colorExact = Boolean(colorKnown && requiredColor === slotHex);
        const quantityKnown = remaining !== null;
        const quantityOk = needed <= 0 ? true : Boolean(quantityKnown && remaining >= needed);
        const comfortOk = needed <= 0 ? true : Boolean(quantityKnown && remaining >= comfortTarget);
        const alreadyUsed = usedPhysical.has(String(key));

        let score = 0;
        if (materialOk) score += 1000;
        if (quantityOk) score += 500;
        if (comfortOk) score += 100;
        if (colorExact) score += 80;
        if (remaining !== null) score += Math.min(remaining, 2000) / 100;
        if (alreadyUsed) score -= 10000;

        return {
          slot, key, materialOk, colorKnown, colorExact,
          quantityKnown, quantityOk, comfortOk,
          remaining, score, alreadyUsed,
        };
      })
      .filter((item) => item.materialOk && !item.alreadyUsed)
      .sort((a, b) => b.score - a.score);

    const chosen = ranked[0] || null;
    if (chosen) usedPhysical.add(String(chosen.key));

    matches.push({
      requirement,
      requiredMaterial,
      requiredColor,
      needed,
      comfortTarget,
      chosen,
    });
  }

  return matches;
}

function historyAmsMatchHtml(match) {
  const req = match.requirement || {};
  const chosen = match.chosen;
  const slotId = req.slot_id ?? "—";

  if (!chosen) {
    return `<div class="history-ams-match bad">
      <div class="history-ams-match-title"><strong>Fichier slot ${escapeHtml(slotId)}</strong><span>❌ Aucun slot AMS compatible</span></div>
      <div class="history-ams-match-meta">${escapeHtml(match.requiredMaterial || "matière inconnue")} · ${escapeHtml(match.requiredColor || "couleur inconnue")} · ${match.needed > 0 ? `${formatWeight(match.needed)} g requis` : "quantité inconnue"}</div>
    </div>`;
  }

  const slot = chosen.slot || {};
  const remainingText = chosen.remaining === null ? "quantité inconnue" : `${formatWeight(chosen.remaining)} g`;
  const enoughClass = chosen.quantityOk ? "ok" : "bad";
  const colorClass = !match.requiredColor || !chosen.colorKnown ? "neutral" : (chosen.colorExact ? "ok" : "warn");
  const comfortClass = chosen.quantityOk && chosen.comfortOk ? "ok" : (chosen.quantityOk ? "warn" : "bad");
  const technicalOk = chosen.materialOk && chosen.quantityOk;

  const identity = [
    slot.brand,
    slot.material,
    slot.subtype,
  ].filter(Boolean).join(" ");

  return `<div class="history-ams-match ${technicalOk ? "ok" : "bad"}">
    <div class="history-ams-match-title">
      <strong>Fichier slot ${escapeHtml(slotId)} → AMS ${escapeHtml(historyAmsSlotNumber(slot))}</strong>
      <span>${technicalOk ? "✅ Compatible" : "❌ Bloquant"}</span>
    </div>
    <div class="history-ams-match-meta">${escapeHtml(identity || slot.material || "Filament")} · ${escapeHtml(slot.color_name || historyNormHex(slot.rgba) || "couleur inconnue")} · ${escapeHtml(remainingText)}</div>
    <div class="history-ams-chips">
      <span class="ok">Matière ${escapeHtml(match.requiredMaterial || "—")}</span>
      <span class="${colorClass}">${chosen.colorExact ? "Couleur exacte" : (match.requiredColor ? `Couleur demandée ${escapeHtml(match.requiredColor)}` : "Couleur non imposée")}</span>
      <span class="${enoughClass}">${chosen.quantityOk ? `Quantité ≥ ${escapeHtml(formatWeight(match.needed))} g` : `Quantité insuffisante pour ${escapeHtml(formatWeight(match.needed))} g`}</span>
      ${match.needed > 0 ? `<span class="${comfortClass}">${chosen.comfortOk ? `Marge confort OK (≥ ${escapeHtml(formatWeight(match.comfortTarget))} g)` : `Marge confort conseillée : ${escapeHtml(formatWeight(match.comfortTarget))} g`}</span>` : ""}
    </div>
  </div>`;
}

function historyExactMatchHtml(match) {
  const req = match?.requirement || {};
  const chosen = match?.chosen || null;
  const slotId = req.slot_id ?? "—";
  const requiredProfile = match?.required_profile_id || "inconnu";
  const requiredMaterial = match?.required_material || req.type || "inconnu";
  const requiredColor = match?.required_color || "";
  const needed = Number(match?.needed_g || 0);
  const comfort = Number(match?.comfort_target_g || 0);

  if (!match?.profile_known) {
    return `<div class="history-ams-match bad">
      <div class="history-ams-match-title">
        <strong>Fichier slot ${escapeHtml(slotId)}</strong>
        <span>⛔ Profil exact inconnu</span>
      </div>
      <div class="history-ams-match-meta">
        ${escapeHtml(requiredMaterial)} · impossible d'auto-sélectionner une famille filament sans identifiant exact.
      </div>
    </div>`;
  }

  if (!chosen) {
    return `<div class="history-ams-match bad">
      <div class="history-ams-match-title">
        <strong>Fichier slot ${escapeHtml(slotId)}</strong>
        <span>❌ Aucun ${escapeHtml(requiredProfile)} chargé</span>
      </div>
      <div class="history-ams-match-meta">
        ${escapeHtml(requiredMaterial)} · profil exact ${escapeHtml(requiredProfile)}
        ${requiredColor ? ` · couleur ${escapeHtml(requiredColor)}` : ""}
        ${needed > 0 ? ` · ${escapeHtml(formatWeight(needed))} g requis` : ""}
      </div>
    </div>`;
  }

  const profileName = chosen.profile_name || chosen.subtype || `${chosen.material || ""} ${chosen.profile_id || ""}`.trim();
  const remaining = Number(chosen.remaining_g);
  const remainingText = Number.isFinite(remaining) ? `${formatWeight(remaining)} g` : "quantité inconnue";
  const colorText = chosen.color_name || chosen.color || "couleur inconnue";
  const colorExact = chosen.color_exact === true;
  const quantityOk = chosen.quantity_ok === true;
  const comfortOk = chosen.comfort_ok === true;
  const technicalOk = chosen.profile_exact === true && quantityOk;

  return `<div class="history-ams-match ${technicalOk ? "ok" : "bad"}">
    <div class="history-ams-match-title">
      <strong>Fichier slot ${escapeHtml(slotId)} → AMS ${escapeHtml(chosen.physical_slot ?? "—")}</strong>
      <span>${technicalOk ? "✅ Profil exact" : "❌ Bloquant"}</span>
    </div>

    <div class="history-ams-match-meta">
      ${escapeHtml([chosen.brand, profileName].filter(Boolean).join(" ") || chosen.material || "Filament")}
      · ${escapeHtml(colorText)}
      · ${escapeHtml(remainingText)}
    </div>

    <div class="history-ams-chips">
      <span class="ok">Matière ${escapeHtml(requiredMaterial)}</span>
      <span class="${chosen.profile_exact ? "ok" : "bad"}">
        Profil ${escapeHtml(requiredProfile)} ${chosen.profile_exact ? "exact" : "incorrect"}
      </span>
      <span class="${colorExact ? "ok" : "warn"}">
        ${colorExact ? "Couleur exacte" : (requiredColor ? `Couleur demandée ${escapeHtml(requiredColor)}` : "Couleur non imposée")}
      </span>
      <span class="${quantityOk ? "ok" : "bad"}">
        ${quantityOk ? `Quantité ≥ ${escapeHtml(formatWeight(needed))} g` : `Quantité insuffisante pour ${escapeHtml(formatWeight(needed))} g`}
      </span>
      ${needed > 0 ? `<span class="${comfortOk ? "ok" : "warn"}">
        ${comfortOk ? `Marge confort OK (≥ ${escapeHtml(formatWeight(comfort))} g)` : `Marge confort conseillée : ${escapeHtml(formatWeight(comfort))} g`}
      </span>` : ""}
    </div>
  </div>`;
}


const historyManualChoiceState = new Map();

function historyChoiceLabel(option) {
  const slot = option?.physical_slot ?? "—";
  const name = [
    option?.brand,
    option?.profile_name || option?.subtype || option?.material,
  ].filter(Boolean).join(" ");
  const colour = option?.color_name || option?.color || "couleur inconnue";
  const remaining = Number(option?.remaining_g);
  const remainingText = Number.isFinite(remaining)
    ? `${formatWeight(remaining)} g`
    : "? g";

  let suffix = "";
  if (option?.exact_profile) {
    suffix = " · correspondant";
  } else if (option?.same_material) {
    suffix = " · re-tranchage";
  } else {
    suffix = " · autre matière / re-tranchage";
  }

  if (option?.quantity_ok === false) {
    suffix += " · quantité insuffisante";
  }

  return `AMS ${slot} — ${name} — ${colour} — ${remainingText}${suffix}`;
}

function historyChoiceOptionHtml(option, selectedValue) {
  const value = String(option?.mapping_value ?? "");
  const selected = String(selectedValue ?? "") === value ? " selected" : "";
  return `<option value="${escapeHtml(value)}"${selected}>${escapeHtml(historyChoiceLabel(option))}</option>`;
}

function historyChoicePlanHtml(group, option) {
  if (!option) {
    return `<div class="history-choice-plan blocked">
      ⛔ Aucune bobine sélectionnée.
    </div>`;
  }

  const requiredProfile = group?.required_profile_id || "profil inconnu";
  const chosenProfile = option?.profile_id || option?.profile_name || option?.subtype || "profil inconnu";
  const quantityOk = option?.quantity_ok === true;

  if (!quantityOk) {
    return `<div class="history-choice-plan blocked">
      ⛔ <strong>Quantité insuffisante.</strong> Ce choix restera bloqué tant que la bobine ne couvre pas la consommation estimée.
    </div>`;
  }

  if (option?.exact_profile) {
    return `<div class="history-choice-plan direct">
      ✅ <strong>Relance directe possible avec le G-code existant.</strong>
      Profil correspondant : ${escapeHtml(requiredProfile)}.
      ${option?.color_exact ? "Couleur correspondante." : "Couleur différente : choix volontaire possible."}
    </div>`;
  }

  if (option?.same_material) {
    return `<div class="history-choice-plan reslice">
      🔄 <strong>Re-tranchage requis.</strong>
      Le fichier utilise ${escapeHtml(requiredProfile)}, tu as choisi ${escapeHtml(chosenProfile)}.
      Wylyn3D devra re-trancher avec ce profil avant la relance.
    </div>`;
  }

  return `<div class="history-choice-plan reslice">
    🔄 <strong>Re-tranchage obligatoire.</strong>
    La matière choisie diffère de celle du fichier. Le G-code actuel ne sera pas réutilisé tel quel.
  </div>`;
}

function historyUpdateManualChoice(archiveId, groupIndex, mappingValue) {
  const state = historyManualChoiceState.get(Number(archiveId));
  if (!state) return;

  const group = state.groups?.[Number(groupIndex)];
  if (!group) return;

  const option = normalizeList(group.options || [], ["options"]).find(
    (item) => String(item?.mapping_value ?? "") === String(mappingValue ?? "")
  );

  state.selected[groupIndex] = option || null;

  const plan = document.querySelector(
    `[data-history-choice-plan="${archiveId}:${groupIndex}"]`
  );
  if (plan) {
    plan.innerHTML = historyChoicePlanHtml(group, option);
  }

  const badge = document.querySelector(
    `[data-history-choice-badge="${archiveId}:${groupIndex}"]`
  );
  if (badge) {
    badge.textContent = option?.exact_profile
      ? "Profil correspondant"
      : option?.reslice_required
        ? "Re-tranchage requis"
        : "Choix manuel";
    badge.className = `history-choice-badge ${
      option?.exact_profile ? "exact" : "reslice"
    }`;
  }
}


const historyEndSpoolPoolState = new Map();

function historyPoolCandidateLabel(candidate) {
  const slot = candidate?.physical_slot ?? "—";
  const name = [
    candidate?.brand,
    candidate?.profile_name || candidate?.subtype || candidate?.material,
  ].filter(Boolean).join(" ");
  const colour = candidate?.color_name || candidate?.color || "couleur inconnue";
  const grams = Number(candidate?.remaining_g);
  return `AMS ${slot} — ${name} — ${colour} — ${
    Number.isFinite(grams) ? `${formatWeight(grams)} g` : "? g"
  }`;
}

function historyPoolRecompute(archiveId, groupIndex) {
  const state = historyEndSpoolPoolState.get(Number(archiveId));
  if (!state) return;

  const group = state.groups?.[Number(groupIndex)];
  if (!group) return;

  const checkboxes = Array.from(
    document.querySelectorAll(
      `[data-history-pool-check="${archiveId}:${groupIndex}"]`
    )
  );

  const selectedValues = new Set(
    checkboxes
      .filter((box) => box.checked)
      .map((box) => String(box.value))
  );

  const candidates = normalizeList(group?.candidates || [], ["candidates"]);
  const selected = candidates.filter(
    (item) => selectedValues.has(String(item?.mapping_value ?? ""))
  );

  selected.sort(
    (a, b) => Number(a?.remaining_g || 0) - Number(b?.remaining_g || 0)
  );

  const total = selected.reduce(
    (sum, item) => sum + Math.max(0, Number(item?.remaining_g || 0)),
    0
  );

  const needed = Math.max(0, Number(group?.needed_g_model || 0));
  const comfort = Math.max(0, Number(group?.comfort_target_g_pre_slice || 0));
  const specialtyPending = selected.some(
    (item) => item?.specialty_review === true
  );

  const technicallyEnough = total >= needed;
  const comfortEnough = total >= comfort;

  const summary = document.querySelector(
    `[data-history-pool-summary="${archiveId}:${groupIndex}"]`
  );

  if (summary) {
    const order = selected.length
      ? selected.map((item) => `AMS ${item?.physical_slot ?? "—"}`).join(" → ")
      : "aucune";

    let verdict = "";
    if (!selected.length) {
      verdict = "⛔ Aucune bobine sélectionnée.";
    } else if (!technicallyEnough) {
      verdict = `⛔ ${formatWeight(total)} g / ${formatWeight(needed)} g : quantité modèle insuffisante.`;
    } else if (specialtyPending) {
      verdict = `⚠️ ${formatWeight(total)} g disponibles, mais au moins un filament spécial demande une validation matériel/profil.`;
    } else if (!comfortEnough) {
      verdict = `⚠️ ${formatWeight(total)} g / ${formatWeight(needed)} g : suffisant avant slice, marge faible.`;
    } else {
      verdict = `✅ ${formatWeight(total)} g / ${formatWeight(needed)} g : pool théoriquement suffisant avant re-tranchage.`;
    }

    summary.innerHTML = `
      <strong>${verdict}</strong>
      <span>Ordre proposé (plus vide d'abord) : ${escapeHtml(order)}</span>
      <small>Validation finale obligatoire après re-tranchage : les purges et transitions peuvent augmenter la consommation.</small>
    `;
    summary.className = `history-pool-summary ${
      technicallyEnough && !specialtyPending ? "ok" : "warn"
    }`;
  }
}

function historyToggleEndSpoolMode(archiveId, groupIndex, enabled) {
  const block = document.querySelector(
    `[data-history-pool-body="${archiveId}:${groupIndex}"]`
  );
  if (block) block.hidden = !enabled;

  if (enabled) {
    historyPoolRecompute(archiveId, groupIndex);
  }
}

window.historyPoolRecompute = historyPoolRecompute;
window.historyToggleEndSpoolMode = historyToggleEndSpoolMode;

async function historyRunPreflight(archiveId) {
  const result = $("historyPreflightResult");
  if (!result) return;

  result.innerHTML = '<div class="history-dialog-loading">Vérification archive + AMS + possibilités de relance…</div>';

  try {
    const data = await request(`/api/prints/history/${archiveId}/preflight`);
    const checks = data?.checks || {};
    const ams = data?.ams_exact || {};
    const matches = normalizeList(ams?.matches || [], ["matches"]);
    const filaments = normalizeList(data?.filaments || [], ["filaments"]);
    const groups = normalizeList(ams?.manual_choices || [], ["manual_choices"]);
    const poolGroups = normalizeList(ams?.end_spool_pools || [], ["end_spool_pools"]);
    const nativeBackup = ams?.native_backup || {};
    const nativeGroups = normalizeList(nativeBackup?.groups || [], ["groups"]);
    const liveSlots = normalizeList(ams?.live_slots || [], ["slots"]);

    const selected = {};
    groups.forEach((group, index) => {
      const suggested = group?.suggested_mapping_value;
      const option = normalizeList(group?.options || [], ["options"]).find(
        (item) => String(item?.mapping_value ?? "") === String(suggested ?? "")
      );
      selected[index] = option || null;
    });

    historyManualChoiceState.set(Number(archiveId), {
      data,
      groups,
      selected,
    });

    historyEndSpoolPoolState.set(Number(archiveId), {
      data,
      groups: poolGroups,
    });

    const filamentHtml = filaments.length ? filaments.map((f, index) => {
      const used = Number(f.used_grams || 0);
      const exactId = f.tray_info_idx || f.slicer_filament || "";
      const match = matches[index] || {};
      const correspondingName =
        match?.chosen?.profile_name
        || match?.chosen?.subtype
        || (exactId ? `profil ${exactId}` : "");

      return `<div class="history-filament-line">
        <span>Slot ${escapeHtml(f.slot_id ?? "—")}</span>
        <strong>${escapeHtml(f.type || "—")}${correspondingName ? ` · ${escapeHtml(correspondingName)}` : ""}</strong>
        <span>${escapeHtml(exactId || "profil exact inconnu")}</span>
        <span>${escapeHtml(f.color || "")}</span>
        <span>${used > 0 ? `${formatWeight(used)} g` : "—"}</span>
      </div>`;
    }).join("") : '<div class="history-empty compact">Aucun besoin filament extrait.</div>';

    const profileKnown = ams.profile_known === true;
    const profileExact = ams.profile_exact === true;
    const quantityReady = ams.quantity_ok === true;
    const colorExact = ams.color_exact === true;
    const comfortReady = ams.comfort_ok === true;
    const technicalReady = ams.technical_ready === true;

    const profileDetail = !profileKnown
      ? "Le 3MF ne fournit pas d'identifiant de famille filament exploitable."
      : profileExact
        ? "Un profil correspondant est chargé dans l'AMS."
        : "Aucun profil correspondant n'est chargé ; un autre profil reste sélectionnable avec re-tranchage.";

    const colorRow = colorExact
      ? historyCheckRow("Couleur", true, "Couleur correspondante")
      : historyWarnRow("Couleur", "Couleur différente : avertissement non bloquant");

    const comfortRow = comfortReady
      ? historyCheckRow("Marge de sécurité", true, "≥ besoin + max(10 %, 5 g)")
      : historyWarnRow("Marge de sécurité", "Le minimum peut être présent sans atteindre la marge confort");

    const manualHtml = groups.length ? groups.map((group, groupIndex) => {
      const options = normalizeList(group?.options || [], ["options"]);
      const suggested = group?.suggested_mapping_value;
      const suggestedOption = options.find(
        (item) => String(item?.mapping_value ?? "") === String(suggested ?? "")
      ) || null;

      const optionHtml = options.map(
        (option) => historyChoiceOptionHtml(option, suggested)
      ).join("");

      const badgeText = suggestedOption?.exact_profile
        ? "Profil correspondant"
        : suggestedOption?.reslice_required
          ? "Re-tranchage requis"
          : "Choix manuel";

      return `<div class="history-manual-choice">
        <div class="history-manual-choice-head">
          <div>
            <strong>Bobine suggérée</strong>
            <small>Fichier slot ${escapeHtml(group?.slot_id ?? "—")}</small>
          </div>
          <span
            class="history-choice-badge ${suggestedOption?.exact_profile ? "exact" : "reslice"}"
            data-history-choice-badge="${archiveId}:${groupIndex}"
          >${escapeHtml(badgeText)}</span>
        </div>

        <label class="history-choice-label">
          <span>Utiliser cette bobine</span>
          <select
            onchange="historyUpdateManualChoice(${Number(archiveId)}, ${groupIndex}, this.value)"
          >
            ${optionHtml}
          </select>
        </label>

        <div
          class="history-choice-plan"
          data-history-choice-plan="${archiveId}:${groupIndex}"
        >${historyChoicePlanHtml(group, suggestedOption)}</div>
      </div>`;
    }).join("") : '<div class="history-empty compact">Aucune bobine AMS disponible.</div>';



    const nativeBackupHtml = nativeGroups.length ? nativeGroups.map((group) => {
      const peers = normalizeList(group?.peers || [], ["peers"]);
      const backupState = group?.backup_state;
      const stateLabel = backupState === true
        ? "Backup AMS ON"
        : backupState === false
          ? "Backup AMS OFF"
          : "État Backup AMS inconnu";

      const stateClass = backupState === true
        ? "ok"
        : backupState === false
          ? "warn"
          : "neutral";

      const peerRows = peers.length ? peers.map((peer, index) => {
        const grams = Number(peer?.remaining_g);
        const gramsText = Number.isFinite(grams)
          ? `${formatWeight(grams)} g`
          : "quantité inconnue";
        const isStart = String(peer?.mapping_value ?? "") === String(group?.starting_mapping_value ?? "");

        return `<div class="history-native-peer ${isStart ? "start" : ""}">
          <div>
            <strong>AMS ${escapeHtml(peer?.physical_slot ?? "—")} — ${escapeHtml(peer?.profile_name || peer?.subtype || peer?.material || "Filament")}</strong>
            <small>${escapeHtml(peer?.color_name || peer?.color || "couleur inconnue")} · ${escapeHtml(gramsText)}</small>
          </div>
          <span>${isStart ? "Départ suggéré" : "Pair de secours"}</span>
        </div>`;
      }).join("") : '<div class="history-empty compact">Aucune bobine strictement même profil + même couleur.</div>';

      const total = Number(group?.known_total_g || 0);
      const need = Number(group?.needed_g || 0);
      const comfort = Number(group?.comfort_target_g || 0);
      const unknown = Number(group?.unknown_quantity_count || 0);

      let verdict = "";
      let verdictClass = "blocked";

      if (!group?.has_backup_chain) {
        verdict = "ℹ️ Pas de chaîne Backup native : il faut au moins deux bobines même profil + même couleur.";
        verdictClass = "neutral";
      } else if (backupState === false) {
        verdict = group?.known_total_sufficient
          ? "⚠️ Pool natif suffisant, mais Filament Backup est OFF sur l’imprimante."
          : "⛔ Backup OFF et quantité connue insuffisante.";
        verdictClass = "warn";
      } else if (backupState !== true) {
        verdict = "⚠️ Chaîne potentielle détectée, mais l’état Filament Backup n’est pas connu.";
        verdictClass = "warn";
      } else if (!group?.known_total_sufficient) {
        verdict = "⛔ Backup ON, mais la quantité connue du groupe ne couvre pas le print.";
        verdictClass = "blocked";
      } else {
        verdict = "✅ Backup AMS natif utilisable : aucun changement de couche à programmer.";
        verdictClass = "ok";
      }

      return `<div class="history-native-backup-card">
        <div class="history-native-backup-head">
          <div>
            <strong>Backup AMS natif</strong>
            <small>${escapeHtml(group?.required_profile_id || "?")} · ${escapeHtml(group?.required_color || "couleur inconnue")}</small>
          </div>
          <span class="history-native-state ${stateClass}">${escapeHtml(stateLabel)}</span>
        </div>

        <div class="history-native-peer-list">
          ${peerRows}
        </div>

        <div class="history-native-total">
          <strong>${escapeHtml(formatWeight(total))} g connus / ${escapeHtml(formatWeight(need))} g requis</strong>
          <span>${group?.known_total_comfort ? `Marge confort OK (≥ ${escapeHtml(formatWeight(comfort))} g)` : `Marge confort : ${escapeHtml(formatWeight(comfort))} g`}</span>
          ${unknown > 0 ? `<small>+ ${unknown} bobine(s) avec quantité inconnue non comptée(s)</small>` : ""}
        </div>

        <div class="history-native-verdict ${verdictClass}">
          ${verdict}
        </div>

        ${group?.has_backup_chain ? `<div class="history-native-note">
          <strong>Départ : AMS ${escapeHtml(group?.starting_physical_slot ?? "—")}</strong>
          <span>Wylyn3D peut choisir la bobine de départ la plus vide.</span>
          <small>Ensuite, les relais à épuisement sont gérés par le firmware AMS ; Wylyn3D ne garantit pas l’ordre des bobines suivantes.</small>
        </div>` : ""}
      </div>`;
    }).join("") : '<div class="history-empty compact">Aucune donnée Backup AMS.</div>';

    const endSpoolHtml = poolGroups.length ? poolGroups.map((group, groupIndex) => {
      const candidates = normalizeList(group?.candidates || [], ["candidates"]);
      const excluded = normalizeList(group?.excluded || [], ["excluded"]);
      const autoSelected = new Set(
        normalizeList(group?.auto_selected_mapping_values || [], ["items"])
          .map((value) => String(value))
      );

      const candidateHtml = candidates.length ? candidates.map((candidate) => {
        const value = String(candidate?.mapping_value ?? "");
        const checked = autoSelected.has(value) ? " checked" : "";
        const specialty = candidate?.specialty_review === true;
        const profileTag = candidate?.exact_profile
          ? "profil correspondant"
          : "même matériau / re-tranchage";
        const specialtyTag = specialty
          ? " · ⚠ spécialité à valider"
          : "";

        return `<label class="history-pool-candidate">
          <input
            type="checkbox"
            value="${escapeHtml(value)}"
            data-history-pool-check="${archiveId}:${groupIndex}"
            onchange="historyPoolRecompute(${Number(archiveId)}, ${groupIndex})"
            ${checked}
          >
          <span>
            <strong>${escapeHtml(historyPoolCandidateLabel(candidate))}</strong>
            <small>${escapeHtml(profileTag + specialtyTag)}</small>
          </span>
        </label>`;
      }).join("") : '<div class="history-empty compact">Aucune bobine de la même famille matériau.</div>';

      const excludedHtml = excluded.length ? `<details class="history-pool-excluded">
        <summary>${excluded.length} autre(s) bobine(s) hors pool de corps</summary>
        ${excluded.map((item) => `<div>
          <span>${escapeHtml(historyPoolCandidateLabel(item))}</span>
          <small>${escapeHtml(item?.pool_reason || "")}${item?.support_interface_candidate ? " · éventuellement utilisable comme support/interface après réglage du slicer" : ""}</small>
        </div>`).join("")}
      </details>` : "";

      return `<div class="history-end-spool-mode">
        <label class="history-mode-toggle">
          <input
            type="checkbox"
            onchange="historyToggleEndSpoolMode(${Number(archiveId)}, ${groupIndex}, this.checked)"
          >
          <span>
            <strong>Mode fin de bobines</strong>
            <small>Cumuler plusieurs bobines ${escapeHtml(group?.required_material || "")} et les consommer de la plus vide à la plus pleine.</small>
          </span>
        </label>

        <div
          class="history-pool-body"
          data-history-pool-body="${archiveId}:${groupIndex}"
          hidden
        >
          <div class="history-pool-candidates">${candidateHtml}</div>
          <div
            class="history-pool-summary"
            data-history-pool-summary="${archiveId}:${groupIndex}"
          ></div>
          ${excludedHtml}
        </div>
      </div>`;
    }).join("") : "";

    result.innerHTML = `<div class="history-checks">
      ${historyCheckRow("Archive lisible", Boolean(checks.archive_readable))}
      ${historyCheckRow("Imprimante joignable", Boolean(checks.printer_reachable), data.printer_name || data.printer_error || "")}
      ${historyCheckRow("Modèle compatible", Boolean(checks.model_compatible), `${data.archive_model || "?"} → ${data.printer_model || "?"}`)}
      ${historyCheckRow("Plateau acquitté", Boolean(checks.plate_clear), data.awaiting_plate_clear ? "Bambuddy attend encore l'acquittement du plateau" : `Plate ${data.resolved_plate_id ?? data.plate_id ?? "?"} · ${data.bed_type || "type inconnu"}`)}
      ${historyCheckRow("Profil correspondant", Boolean(profileKnown && profileExact), profileDetail)}
      ${historyCheckRow("AMS live", liveSlots.length > 0, `${liveSlots.length} bobine${liveSlots.length > 1 ? "s" : ""} chargée${liveSlots.length > 1 ? "s" : ""}`)}
      ${historyCheckRow("Quantité minimale", quantityReady, quantityReady ? "La proposition automatique couvre la consommation estimée" : "La proposition automatique n'est pas suffisante")}
      ${colorRow}
      ${comfortRow}
    </div>

    <div class="history-filament-requirements">
      <h4>Profil correspondant au fichier</h4>
      ${filamentHtml}
    </div>

    <div class="history-ams-section">
      <h4>Choix de la bobine</h4>
      ${manualHtml}
    </div>

    <div class="history-ams-section">
      <h4>Finir des bobines</h4>

      <div class="history-finish-mode-block">
        <div class="history-finish-mode-title">
          <strong>1 · Backup AMS natif</strong>
          <small>Même profil + même couleur · bascule automatique à épuisement · pas de re-tranchage pour provoquer le relais.</small>
        </div>
        ${nativeBackupHtml}
      </div>

      <div class="history-finish-mode-block">
        <div class="history-finish-mode-title">
          <strong>2 · Pool multi-profils</strong>
          <small>Variantes compatibles · sélection multiple · re-tranchage et validation des purges avant relance.</small>
        </div>
        ${endSpoolHtml}
      </div>
    </div>

    <div class="history-preflight-lock ready">
      ℹ️ <strong>Le choix manuel est maintenant prévisualisé.</strong>
      Un autre profil ou une autre matière n'est plus interdit : Wylyn3D demande un re-tranchage avant relance.
      RELANCER reste volontairement verrouillé dans cette V2.4 READONLY.
    </div>`;
  } catch (error) {
    result.innerHTML = `<div class="history-dialog-error">${escapeHtml(error.message)}</div>`;
  }
}



window.historyUpdateManualChoice = historyUpdateManualChoice;

function historyCompactTopbarInit() {
  const topbar = document.querySelector(".topbar");
  if (!topbar || topbar.dataset.historyCompactReady === "1") return;

  topbar.dataset.historyCompactReady = "1";

  // WYLYN3D_TOPBAR_HYSTERESIS_V1
  //
  // Deux seuils évitent l'oscillation lorsque le changement
  // de hauteur du bandeau modifie lui-même la position de scroll.
  const COMPACT_ENTER_Y = 120;
  const COMPACT_EXIT_Y = 40;

  const update = () => {
    const y = window.scrollY;

    if (topbar.classList.contains("is-compact")) {
      if (y < COMPACT_EXIT_Y) {
        topbar.classList.remove("is-compact");
      }

      return;
    }

    if (y > COMPACT_ENTER_Y) {
      topbar.classList.add("is-compact");
    }
  };

  window.addEventListener("scroll", update, {passive:true});
  update();
}

function historyInit() {
  const panel = $("printHistoryPanel"); if (!panel) return;
  $("historyRefresh")?.addEventListener("click", () => historyLoad({reset:true}));
  $("historyLoadMore")?.addEventListener("click", () => historyLoad({reset:false}));
  $("historySearch")?.addEventListener("input", (event) => {
    clearTimeout(historySearchTimer);
    historySearchTimer = setTimeout(() => { historyQuery = String(event.target.value || "").trim(); historyLoad({reset:true}); }, 320);
  });
  panel.addEventListener("click", (event) => {
    const filter = event.target.closest("[data-history-filter]");
    if (filter) {
      panel.querySelectorAll("[data-history-filter]").forEach((button) => button.classList.toggle("active", button === filter));
      historyFavoritesOnly = filter.dataset.historyFilter === "favorites";
      historyLoad({reset:true}); return;
    }
    const item = event.target.closest("[data-history-id]");
    if (item) historyShowDetail(Number(item.dataset.historyId));
  });
  $("historyModal")?.addEventListener("click", (event) => {
    if (event.target.closest("[data-history-close]")) { historyCloseModal(); return; }
    const preflight = event.target.closest("[data-history-preflight]");
    if (preflight) historyRunPreflight(Number(preflight.dataset.historyPreflight));
  });
  document.addEventListener("keydown", (event) => { if (event.key === "Escape") historyCloseModal(); });
  historyLoad({reset:true});
}

function mwInitialiseInterface() {
  historyCompactTopbarInit();
  historyInit();

  const button = $("makerworldResolveButton");
  const input = $("makerworldUrl");

  if (!button || !input) {
    return;
  }

  button.addEventListener(
    "click",
    mwResolveCurrentUrl
  );

  input.addEventListener(
    "keydown",
    (event) => {
      if (event.key === "Enter") {
        event.preventDefault();
        mwResolveCurrentUrl();
      }
    }
  );

  mwLoadDashboard();
}

if (document.readyState === "loading") {
  document.addEventListener(
    "DOMContentLoaded",
    mwInitialiseInterface
  );
}
else {
  mwInitialiseInterface();
}


/* W3 Web : sélection de catalogue en cascade, sans datalist natif Android.
   Les suggestions font partie du flux normal du formulaire : aucune superposition.
   Le filtrage HTTP ne transmet que des sélections exactes du catalogue.
   La saisie libre et la validation existante de création restent inchangées. */
(() => {
  'use strict';
  const $ = id => document.getElementById(id);
  const facets = [
    {id:'createMaterial', key:'materials', param:'material'},
    {id:'createSubtype', key:'subtypes', param:'subtype'},
    {id:'createBrand', key:'brands', param:'brand'},
    {id:'createColor', key:'colors', param:'color'},
  ];
  const normalize = value => String(value || '').trim().toLocaleLowerCase('fr-FR');
  const names = (arr, key) => (Array.isArray(arr) ? arr : [])
    .map(item => key === 'colors' ? (typeof item === 'string' ? item : item?.color_name) : item)
    .filter(item => typeof item === 'string' && item.trim());
  const unique = arr => [...new Map(arr.map(s => [normalize(s), s.trim()])).values()];
  const MAX_RESULTS = 9;
  let catalog = null;
  let current = null;
  let active = null;
  let highlighted = -1;
  let shownValues = [];
  let pendingTimer = null;
  let controller = null;
  let generation = 0;
  let initialized = false;

  function closeSuggestions() {
    for (const f of facets) {
      const box = $(`${f.id}Choices`);
      if (box) { box.hidden = true; box.replaceChildren(); }
      $(f.id)?.setAttribute('aria-expanded', 'false');
      $(f.id)?.removeAttribute('aria-activedescendant');
    }
    active = null;
    highlighted = -1;
    shownValues = [];
  }

  function setHighlight(index) {
    if (!active || !shownValues.length) return;
    highlighted = (index + shownValues.length) % shownValues.length;
    const box = $(`${active}Choices`);
    for (const [i, node] of [...box.querySelectorAll('.w3-facet-choice')].entries()) {
      node.classList.toggle('active', i === highlighted);
      node.setAttribute('aria-selected', i === highlighted ? 'true' : 'false');
      if (i === highlighted) node.scrollIntoView({block:'nearest'});
    }
    $(active).setAttribute('aria-activedescendant', `${active}Option${highlighted}`);
  }

  function choose(id, value) {
    const input = $(id);
    if (!input) return;
    input.value = value;
    input.dispatchEvent(new Event('input', {bubbles:true}));
    input.dispatchEvent(new Event('change', {bubbles:true}));
    closeSuggestions();
    // No forced scroll or artificial keyboard opening on Android.
  }

  function showSuggestions(id) {
    if (active !== id) return;
    const facet = facets.find(f => f.id === id);
    const input = $(id);
    const box = $(`${id}Choices`);
    if (!facet || !input || !box || !current) return;
    const typed = normalize(input.value);
    const options = unique(names(current[facet.key], facet.key));
    // Une saisie incomplète reste libre, seule une valeur entière active la cascade.
    const matches = options.filter(value => normalize(value).includes(typed)).slice(0, MAX_RESULTS);
    box.replaceChildren();
    highlighted = -1;
    shownValues = matches;
    if (!matches.length) {
      box.hidden = true;
      input.setAttribute('aria-expanded','false');
      input.removeAttribute('aria-activedescendant');
      return;
    }
    const fragment = document.createDocumentFragment();
    for (const [idx, value] of matches.entries()) {
      const button = document.createElement('button');
      button.type = 'button';
      button.id = `${id}Option${idx}`;
      button.className = 'w3-facet-choice';
      button.setAttribute('role','option');
      button.setAttribute('aria-selected','false');
      button.textContent = value; // Texte du catalogue, jamais HTML.
      button.addEventListener('pointerdown', e => e.preventDefault());
      button.addEventListener('click', () => choose(id,value));
      fragment.appendChild(button);
    }
    box.appendChild(fragment);
    box.hidden = false;
    input.setAttribute('aria-expanded','true');
  }

  function selectedFilters() {
    const params = new URLSearchParams();
    if (!catalog) return params;
    for (const f of facets) {
      const typed = $(f.id)?.value?.trim();
      if (!typed) continue;
      const available = unique(names(catalog[f.key], f.key));
      if (available.some(s => normalize(s) === normalize(typed))) params.set(f.param,typed);
    }
    return params;
  }

  function updateNotice(data) {
    const notice = $('w3FacetNotice');
    if (!notice) return;
    const count = Number(data?.counts?.variants);
    notice.textContent = Number.isFinite(count) ?
      (count > 0 ? `${count} combinaison(s) du catalogue correspondent aux sélections.` :
      'Aucune combinaison connue : vérifie les choix ou utilise la saisie libre pour un nouveau filament.') :
      'Sélectionne une suggestion pour affiner les champs suivants. La saisie libre reste possible.';
  }

  async function reload() {
    if (!initialized) return;
    const seq = ++generation;
    controller?.abort();
    controller = new AbortController();
    try {
      const query = selectedFilters();
      const path = '/api/station/product-options' + (query.size ? '?' + query : '');
      const response = await fetch(path, {cache:'no-store', signal:controller.signal});
      if (!response.ok) throw Error(`HTTP ${response.status}`);
      const data = await response.json();
      if (seq !== generation) return;
      if (!catalog) catalog = data;
      current = data;
      updateNotice(data);
      if (active) showSuggestions(active);
    } catch(error) {
      if (error?.name === 'AbortError') return;
      console.warn('[W3D] Facettes indisponibles :', error);
      const notice = $('w3FacetNotice');
      if (notice) notice.textContent='Suggestions momentanément indisponibles. Saisie libre possible.';
      closeSuggestions();
    }
  }

  function schedule() {
    clearTimeout(pendingTimer);
    pendingTimer = setTimeout(reload, 260);
  }

  for (const f of facets) {
    const input = $(f.id);
    const wrapper = document.querySelector(`[data-facet-field="${f.id}"]`);
    if (!input || !wrapper) continue;
    input.addEventListener('focus', () => {
      closeSuggestions();
      active = f.id;
      if (!initialized) { initialized = true; reload(); }
      else showSuggestions(f.id);
    });
    input.addEventListener('input', () => {
      // Actualisation locale immédiate (pas d'appel réseau par frappe).
      if (active === f.id) showSuggestions(f.id);
      schedule();
    });
    input.addEventListener('change', schedule);
    input.addEventListener('keydown', event => {
      if (event.key === 'Escape') {
        closeSuggestions(); return;
      }
      if (event.key === 'ArrowDown' || event.key === 'ArrowUp') {
        if (active !== f.id) active = f.id;
        showSuggestions(f.id);
        if (shownValues.length) {
          event.preventDefault();
          setHighlight(highlighted + (event.key === 'ArrowDown' ? 1 : -1));
        }
      } else if (event.key === 'Enter' && active === f.id && highlighted >= 0) {
        event.preventDefault();
        choose(f.id, shownValues[highlighted]);
      }
    });
    wrapper.addEventListener('focusout', event => {
      if (!wrapper.contains(event.relatedTarget)) closeSuggestions();
    });
  }
  document.addEventListener('pointerdown', event => {
    if (active && !event.target.closest('.w3-facet-field')) closeSuggestions();
  });
  document.addEventListener('submit', event => {
    if (event.target?.id === 'quickSpoolForm') closeSuggestions();
  }, true);
})();

// W3_P24B_CORE_CATALOG_20261026
// Reads only Bambuddy catalogue through the authenticated Web Bridge proxy.
// Never interferes with measured weight, NFC or spool creation transport.
let w3P24BCatalogLoading = false;
let w3P24BCatalogSeq = 0;
async function w3P24BLoadCoreCatalog() {
  const select = $("createCoreCatalog");
  const status = $("createCoreCatalogStatus");
  const refresh = $("createCoreCatalogRefresh");
  if (!select || w3P24BCatalogLoading) return;
  const seq = ++w3P24BCatalogSeq;
  const previouslySelected = select.value;
  w3P24BCatalogLoading = true;
  refresh.disabled = true;
  status.textContent = "Chargement du catalogue Bambuddy…";
  try {
    const data = await request("/api/web/spools/core-catalog", {cache:"no-store"});
    if (seq !== w3P24BCatalogSeq) return;
    if (!data || !Array.isArray(data.items)) throw new Error("Réponse catalogue incorrecte");
    const frag = document.createDocumentFragment();
    const manual = document.createElement("option");
    manual.value = "";
    manual.textContent = "Valeur personnalisée / saisie manuelle";
    frag.appendChild(manual);
    for (const item of data.items) {
      const id = Number(item.id);
      const weight = Number(item.weight);
      if (!Number.isSafeInteger(id) || id < 1 || !Number.isInteger(weight) || weight < 0 || weight > 5000) continue;
      const opt = document.createElement("option");
      opt.value = String(id);
      opt.dataset.weight = String(weight);
      opt.textContent = `${String(item.name || "Bobine")} — ${weight} g`;
      frag.appendChild(opt);
    }
    select.replaceChildren(frag);
    if (previouslySelected && [...select.options].some(opt => opt.value === previouslySelected)) {
      select.value = previouslySelected;
    }
    status.textContent = data.items.length
      ? `${data.items.length} modèles Bambuddy disponibles. Choisis-en un pour renseigner automatiquement la tare.`
      : "Le catalogue Bambuddy est vide : entre la tare manuellement.";
  } catch (error) {
    // Do not erase selection or prevent creating a spool.
    status.textContent = `Catalogue indisponible (${error.message}). Saisie manuelle conservée.`;
  } finally {
    w3P24BCatalogLoading = false;
    refresh.disabled = false;
  }
}

$("createCoreCatalog")?.addEventListener("change", () => {
  const select = $("createCoreCatalog");
  const opt = select.selectedOptions[0];
  if (!opt || !select.value) return;
  const value = Number(opt.dataset.weight);
  if (!Number.isInteger(value) || value < 0 || value > 5000) return;
  $("createCore").value = String(value);
  updateQuickCreatePreview();
});
$("createCore")?.addEventListener("input", () => {
  // A manual edit always takes precedence over an earlier catalogue selection.
  $("createCoreCatalog").value = "";
});
$("createCoreCatalogRefresh")?.addEventListener("click", w3P24BLoadCoreCatalog);
// Initial read is async; never blocks the form and causes no repeated polling.
w3P24BLoadCoreCatalog();

// W3_P24C_SEARCHABLE_TARES_20261026
// Progressive enhancement on P24B-R1: keep its hidden native select as the
// single source for selection/automatic tare, only replace the large mobile list.
(function w3P24CInitSearchableCore() {
  const select = $("createCoreCatalog");
  const input = $("createCoreCatalogSearch");
  const results = $("createCoreCatalogResults");
  const picker = input?.closest(".w3-p24c-search-area");
  if (!select || !input || !results || !picker) return;
  const LIMIT = 10;
  let visibleMatches = [];
  let highlighted = 0;

  function normalized(value) {
    return String(value || "").normalize("NFD")
      .replace(/[\u0300-\u036f]/g, "").toLocaleLowerCase("fr")
      .replace(/\s+/g, " ").trim();
  }
  function close() {
    results.hidden = true;
    input.setAttribute("aria-expanded", "false");
    input.removeAttribute("aria-activedescendant");
  }
  function open() {
    results.hidden = false;
    input.setAttribute("aria-expanded", "true");
  }
  function options() {
    return Array.from(select.options).filter(opt => opt.value && opt.dataset.weight !== undefined);
  }
  function choose(opt) {
    select.value = opt.value;
    input.value = opt.textContent;
    input.dataset.selectedCore = opt.value;
    // P24B-R1 already listens for change and updates the numeric tare + preview.
    select.dispatchEvent(new Event("change", {bubbles: true}));
    close();
  }
  function message(value) {
    const note = document.createElement("div");
    note.className = "w3-p24c-search-note";
    note.textContent = value;
    results.appendChild(note);
  }
  function render() {
    const query = normalized(input.value);
    results.replaceChildren();
    visibleMatches = [];
    highlighted = 0;
    if (!query) {
      message("Tape une lettre ou un nom pour filtrer le catalogue.");
      open();
      return;
    }
    visibleMatches = options().filter(opt => normalized(opt.textContent).includes(query));
    if (!visibleMatches.length) {
      message("Aucun modèle correspondant. Tu peux toujours saisir le poids manuellement.");
      open();
      return;
    }
    for (const [i, opt] of visibleMatches.slice(0, LIMIT).entries()) {
      const button = document.createElement("button");
      button.type = "button";
      button.id = `w3p24c-option-${i}`;
      button.className = "w3-p24c-search-option";
      button.setAttribute("role", "option");
      button.setAttribute("aria-selected", "false");
      button.textContent = opt.textContent;
      button.addEventListener("click", () => choose(opt));
      results.appendChild(button);
    }
    if (visibleMatches.length > LIMIT) {
      message(`${visibleMatches.length} résultats : précise ta recherche pour voir les autres modèles.`);
    }
    open();
  }
  function highlight(index) {
    const buttons = Array.from(results.querySelectorAll(".w3-p24c-search-option"));
    if (!buttons.length) return;
    highlighted = (index + buttons.length) % buttons.length;
    buttons.forEach((b,i) => b.setAttribute("aria-selected", i === highlighted ? "true" : "false"));
    input.setAttribute("aria-activedescendant", buttons[highlighted].id);
    buttons[highlighted].scrollIntoView({block:"nearest"});
  }
  input.addEventListener("focus", () => {
    if (input.dataset.selectedCore) input.select();
    render();
  });
  input.addEventListener("input", () => {
    // Searching another model must not overwrite the existing numeric tare.
    select.value = "";
    delete input.dataset.selectedCore;
    render();
  });
  input.addEventListener("keydown", (event) => {
    if (event.key === "Escape") { close(); return; }
    if (event.key === "ArrowDown" || event.key === "ArrowUp") {
      event.preventDefault();
      if (results.hidden) render();
      else highlight(highlighted + (event.key === "ArrowDown" ? 1 : -1));
    }
    if (event.key === "Enter" && !results.hidden && visibleMatches.length) {
      event.preventDefault();
      const index = Number.isInteger(highlighted) ? highlighted : 0;
      choose(visibleMatches[Math.min(index, LIMIT - 1)]);
    }
  });
  // Preserve normal manual tare behavior of P24B-R1, clear the visible match too.
  $("createCore")?.addEventListener("input", () => {
    input.value = "";
    delete input.dataset.selectedCore;
    close();
  });
  document.addEventListener("pointerdown", (event) => {
    if (!picker.contains(event.target)) close();
  });
  // P24B-R1 replaces the list asynchronously after loading or refreshing.
  const observer = new MutationObserver(() => {
    if (!select.value && input.dataset.selectedCore) {
      const saved = Array.from(select.options).find(opt => opt.value === input.dataset.selectedCore);
      if (!saved) {input.value = "";delete input.dataset.selectedCore;}
      else input.value = saved.textContent;
    }
    if (!results.hidden) render();
  });
  observer.observe(select, {childList:true});
})();

