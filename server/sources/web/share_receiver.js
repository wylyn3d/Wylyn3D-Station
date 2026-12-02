(() => {
  "use strict";

  function normaliseMakerWorld(value) {
    try {
      const parsed = new URL(value);
      const host = parsed.hostname.toLowerCase();

      if (
        parsed.protocol !== "https:" ||
        (
          host !== "makerworld.com" &&
          !host.endsWith(".makerworld.com")
        )
      ) {
        return "";
      }

      return parsed.href;
    }
    catch (_) {
      return "";
    }
  }

  function consumeSharedUrl() {
    const params = new URLSearchParams(location.search);
    const shared = normaliseMakerWorld(
      params.get("makerworld_url") ||
      params.get("makerworld_share") ||
      ""
    );

    if (!shared) {
      return;
    }

    // WYLYN3D_SHARE_OPEN_MODELS_TAB_V1
    if (typeof window.wylynOpenTab === "function") {
      window.wylynOpenTab("models", {
        scrollTop: true,
        remember: true,
      });
    }

    const input = document.getElementById("makerworldUrl");

    if (!input) {
      console.warn(
        "Wylyn3D share target: champ makerworldUrl introuvable."
      );
      return;
    }

    input.value = shared;
    input.dispatchEvent(new Event("input", { bubbles: true }));
    input.dispatchEvent(new Event("change", { bubbles: true }));

    // Supprime le paramètre pour éviter une seconde analyse sur un simple refresh.
    history.replaceState(null, "", "/");

    // Le bouton existant ne fait qu'analyser/résoudre le lien MakerWorld.
    // Il n'imprime, ne tranche et n'ajoute rien à la file.
    const button = document.getElementById("makerworldResolveButton");

    if (button && !button.disabled) {
      window.setTimeout(() => button.click(), 250);
    }
    else {
      input.focus();
    }
  }

  if (document.readyState === "loading") {
    document.addEventListener(
      "DOMContentLoaded",
      consumeSharedUrl,
      { once: true }
    );
  }
  else {
    consumeSharedUrl();
  }
})();
