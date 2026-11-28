// WYLYN3D_P1S_LIGHT_QUICK_BUTTON_V1
(function () {
  "use strict";

  const activePrinterId = () => Number(window.w3SelectedPrinterId?.() || 0);
  const QUICK_ID = "wylyn3dP1sLightQuickButtonV1";
  const STYLE_ID = "wylyn3dP1sLightQuickStyleV1";
  const CAMERA_ID = "wylyn3dCameraQuickButtonV2";
  const SETTINGS_ID = "wylyn3dPrintSettingsButtonV1";
  const SETTINGS_MODAL_ID = "wylyn3dPrintSettingsModalV1";
  const POLL_MS = 2500;
  const POSITION_MS = 350;

  let currentOn = null;
  let connected = null;
  let busy = false;
  let lastError = "";
  let stateTimer = null;
  let positionTimer = null;
  let observer = null;
  let positionFrame = null;

  async function api(path, options = {}) {
    const response = await fetch(path, {
      cache: "no-store",
      headers: {
        "Accept": "application/json",
        "Content-Type": "application/json",
        ...(options.headers || {}),
      },
      ...options,
    });

    let body = {};
    try {
      body = await response.json();
    }
    catch (_) {
      body = {};
    }

    if (!response.ok) {
      throw new Error(
        body?.detail ||
        body?.message ||
        `Erreur HTTP ${response.status}`
      );
    }

    return body;
  }

  function elementVisible(element) {
    if (!element) {
      return false;
    }

    const style = window.getComputedStyle(element);
    return (
      style.display !== "none" &&
      style.visibility !== "hidden" &&
      Number(style.opacity || 1) !== 0 &&
      element.getClientRects().length > 0
    );
  }

  function modalVisible() {
    return elementVisible(
      document.getElementById(SETTINGS_MODAL_ID)
    );
  }

  function quickNode() {
    return document.getElementById(QUICK_ID);
  }

  function ensureStyle() {
    if (document.getElementById(STYLE_ID)) {
      return;
    }

    const style = document.createElement("style");
    style.id = STYLE_ID;
    style.textContent = `
      #${QUICK_ID} {
        position: fixed;
        right: 14px;
        bottom: max(80px,
          calc(env(safe-area-inset-bottom, 0px) + 76px));
        transition: bottom .18s ease;
        z-index: 9002;
        display: none;
        align-items: center;
        justify-content: center;
        gap: 9px;
        min-width: 142px;
        min-height: 64px;
        padding: 0 20px;
        border: 1px solid #526170;
        border-radius: 999px;
        background: rgba(17, 25, 32, .97);
        color: #f5f8fb;
        box-shadow: 0 13px 34px rgba(0, 0, 0, .38);
        font: inherit;
        font-weight: 850;
        cursor: pointer;
        touch-action: manipulation;
        transition:
          border-color 150ms ease,
          background 150ms ease,
          color 150ms ease,
          opacity 150ms ease;
      }

      #${QUICK_ID} .wylyn-light-quick-icon-v1 {
        font-size: 21px;
        line-height: 1;
        filter: grayscale(1);
      }

      #${QUICK_ID}.is-on {
        border-color: #e4ad2f;
        background: rgba(82, 62, 15, .97);
        color: #ffe38a;
        box-shadow:
          0 13px 34px rgba(0, 0, 0, .38),
          0 0 0 2px rgba(228, 173, 47, .16);
      }

      #${QUICK_ID}.is-on .wylyn-light-quick-icon-v1 {
        filter: none;
      }

      #${QUICK_ID}.has-error {
        border-color: #e44c4c;
        color: #ffb7b7;
      }

      #${QUICK_ID}:disabled {
        opacity: .56;
        cursor: default;
      }

      #${CAMERA_ID}.wylyn-camera-above-next-v2
      ~ #${QUICK_ID} {
        bottom: max(154px,
          calc(env(safe-area-inset-bottom, 0px) + 150px));
      }

      #${QUICK_ID}.wylyn-light-above-next-v1 {
        bottom: max(154px,
          calc(env(safe-area-inset-bottom, 0px) + 150px));
      }

      @media (max-width: 760px) {
        #${QUICK_ID} {
          width: 58px;
          min-width: 58px;
          height: 58px;
          min-height: 58px;
          padding: 0;
        }

        #${QUICK_ID} .wylyn-light-quick-label-v1 {
          display: none;
        }

        #${QUICK_ID} .wylyn-light-quick-icon-v1 {
          font-size: 24px;
        }
      }
    `;
    document.head.appendChild(style);
  }

  function ensureQuickButton() {
    let button = quickNode();
    if (button) {
      return button;
    }

    ensureStyle();

    button = document.createElement("button");
    button.id = QUICK_ID;
    button.type = "button";
    button.innerHTML = `
      <span
        class="wylyn-light-quick-icon-v1"
        aria-hidden="true"
      >💡</span>
      <span class="wylyn-light-quick-label-v1">
        Lumière
      </span>
    `;

    button.addEventListener("click", (event) => {
      event.preventDefault();
      event.stopPropagation();
      toggle();
    });

    document.body.appendChild(button);
    render();
    return button;
  }

  function render() {
    const button = ensureQuickButton();
    const label = button.querySelector(
      ".wylyn-light-quick-label-v1"
    );

    button.classList.toggle("is-on", currentOn === true);
    button.classList.toggle("is-off", currentOn === false);
    button.classList.toggle("is-busy", busy);
    button.classList.toggle("has-error", Boolean(lastError));

    if (label) {
      label.textContent = busy
        ? "Envoi…"
        : "Lumière";
    }

    let title = "Lecture de l'état de la lumière…";
    if (lastError) {
      title = `Lumière indisponible : ${lastError}`;
    }
    else if (connected === false) {
      title = "Imprimante hors ligne";
    }
    else if (currentOn === true) {
      title = "Éteindre la lumière de la P1S";
    }
    else if (currentOn === false) {
      title = "Allumer la lumière de la P1S";
    }

    button.title = title;
    button.setAttribute("aria-label", title);
    button.setAttribute(
      "aria-pressed",
      currentOn === true ? "true" : "false"
    );
    button.disabled = (
      busy ||
      connected === false ||
      typeof currentOn !== "boolean"
    );
  }

  async function refresh() {
    if (busy) {
      return;
    }

    const requestedId = activePrinterId();
    if (!requestedId || !window.w3PrinterSelectionReady?.()) return;
    try {
      const result = await api(
        `/api/mobile/printer/${requestedId}/light`
      );
      if (requestedId !== activePrinterId()) return;

      currentOn = typeof result?.on === "boolean"
        ? result.on
        : null;
      connected = result?.connected !== false;
      lastError = "";
    }
    catch (error) {
      currentOn = null;
      connected = null;
      lastError = error?.message || "État indisponible";
    }

    render();
  }

  async function toggle() {
    if (busy || typeof currentOn !== "boolean") {
      return;
    }

    const targetId = activePrinterId();
    if (!window.w3RequireMatchingPrinter?.(targetId, 'éclairage')) return;
    const wanted = !currentOn;
    busy = true;
    lastError = "";
    render();

    try {
      const result = await api(
        `/api/mobile/printer/${targetId}/light`,
        {
          method: "POST",
          body: JSON.stringify({ on: wanted }),
        }
      );

      currentOn = typeof result?.on === "boolean"
        ? result.on
        : wanted;
      connected = result?.connected !== false;
      lastError = "";

      window.dispatchEvent(
        new CustomEvent("wylyn3d:printer-light-state", {
          detail: {
            on: currentOn,
            connected,
          },
        })
      );
    }
    catch (error) {
      lastError = error?.message || "Commande refusée";
    }
    finally {
      busy = false;
      render();
      window.setTimeout(refresh, 650);
    }
  }

  function overlap(aLeft, aWidth, bRect, gap = 8) {
    const aRight = aLeft + aWidth;
    return (
      aLeft < bRect.right + gap &&
      aRight > bRect.left - gap
    );
  }

  function positionQuickButton() {
    const button = ensureQuickButton();
    const camera = document.getElementById(CAMERA_ID);

    if (
      camera &&
      camera.parentNode &&
      camera.nextElementSibling !== button
    ) {
      camera.parentNode.insertBefore(
        button,
        camera.nextSibling
      );
    }

    if (camera && !camera.dataset.wylynLightSyncV1) {
      camera.dataset.wylynLightSyncV1 = "1";
      new MutationObserver(() => {
        const b = document.getElementById(QUICK_ID);
        if (b) {
          b.classList.toggle(
            "wylyn-light-above-next-v1",
            camera.classList.contains(
              "wylyn-camera-above-next-v2"
            )
          );
        }
      }).observe(camera, {
        attributes: true,
        attributeFilter: ["class"]
      });
    }

    if (!elementVisible(camera) || modalVisible()) {
      button.style.display = "none";
      return;
    }

    button.style.display = "inline-flex";

    if (positionFrame) {
      window.cancelAnimationFrame(positionFrame);
    }

    positionFrame = window.requestAnimationFrame(() => {
      positionFrame = null;

      if (!elementVisible(camera) || modalVisible()) {
        button.style.display = "none";
        return;
      }

      // WYLYN3D_LIGHT_BUTTON_FIXED_POSITION_V2
      // Position calculee a partir du vrai rectangle du bouton
      // camera (deja rendu correctement en CSS statique), plutot
      // que de dupliquer une formule calc()/env() complexe en JS
      // qui pourrait etre mal interpretee en style inline.
      const cameraRect = camera.getBoundingClientRect();

      button.classList.toggle(
        "wylyn-light-above-next-v1",
        camera.classList.contains(
          "wylyn-camera-above-next-v2"
        )
      );
      const bottomOffset = Math.round(
        window.innerHeight - cameraRect.bottom
      );

      const lightRect = button.getBoundingClientRect();
      const centeredTop = Math.round(
        cameraRect.top +
        (cameraRect.height - lightRect.height) / 2
      );

    });
  }

  function start() {
    ensureQuickButton();
    render();
    positionQuickButton();
    refresh();

    observer = new MutationObserver(positionQuickButton);
    observer.observe(document.body, {
      childList: true,
      subtree: true,
    });

    stateTimer = window.setInterval(refresh, POLL_MS);
    positionTimer = window.setInterval(
      positionQuickButton,
      POSITION_MS
    );

    window.addEventListener(
      "resize",
      positionQuickButton,
      { passive: true }
    );
    window.addEventListener(
      "scroll",
      positionQuickButton,
      { passive: true }
    );
    window.addEventListener(
      "focus",
      refresh
    );
    window.addEventListener('wylyn3d:printerchange', () => {
      currentOn = null;
      connected = null;
      render();
      refresh();
    });

    window.addEventListener(
      "pagehide",
      () => {
        observer?.disconnect();
        if (stateTimer) {
          window.clearInterval(stateTimer);
        }
        if (positionTimer) {
          window.clearInterval(positionTimer);
        }
        if (positionFrame) {
          window.cancelAnimationFrame(positionFrame);
        }
      },
      { once: true }
    );
  }

  if (document.readyState === "loading") {
    document.addEventListener(
      "DOMContentLoaded",
      start,
      { once: true }
    );
  }
  else {
    start();
  }
})();

/* WYLYN3D_LIGHT_MIRROR_V3 */
(function () {
  var Q = "wylyn3dP1sLightQuickButtonV1";
  var C = "wylyn3dCameraQuickButtonV2";
  var GAP = 10;

  function tick() {
    var b = document.getElementById(Q);
    var c = document.getElementById(C);

    if (b && c) {
      var st = window.getComputedStyle(c);

      if (st.display !== "none") {
        if (b.style.transition !== "none") {
          b.style.transition = "none";
        }

        var cb = parseFloat(st.bottom) || 0;
        var ch = c.offsetHeight || 52;
        var target = Math.round(cb + ch + GAP) + "px";

        if (b.style.bottom !== target) {
          b.style.bottom = target;
        }
      }
    }

    window.requestAnimationFrame(tick);
  }

  window.requestAnimationFrame(tick);
})();
