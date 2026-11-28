/* WYLYN3D_SPOOL_CARD_JS_V1 */
/* WYLYN3D_ACTIVE_STOCK_UI_V1 */
(() => {
  const match = window.location.pathname.match(
    /^\/spool\/(W3-[0-9A-Fa-f]+)\/?$/
  );

  if (!match) return;

  const w3Id = match[1].toUpperCase();
  document.body.classList.add("w3-spool-mode");

  const escapeHtml = (value) =>
    String(value ?? "")
      .replaceAll("&", "&amp;")
      .replaceAll("<", "&lt;")
      .replaceAll(">", "&gt;")
      .replaceAll('"', "&quot;")
      .replaceAll("'", "&#039;");

  const grams = (value) => {
    const n = Number(value || 0);
    return `${Math.round(n).toLocaleString("fr-FR")} g`;
  };

  const pct = (value) => {
    const n = Number(value || 0);
    return `${Math.round(n)} %`;
  };

  const bridgeBase = ""; // Nginx same-origin /api/, compatible HTTPS et Tailscale.

  async function loadCard() {
    document.body.innerHTML = `
      <main class="w3-spool-shell">
        <div class="w3-spool-brandbar">
          <div class="w3-spool-logo">Wylyn3D</div>
          <div class="w3-spool-source">Inventaire Bambuddy</div>
        </div>
        <section class="w3-spool-card">
          <div class="w3-spool-status">Lecture du stock actuel…</div>
        </section>
      </main>
    `;

    try {
      const response = await fetch(
        `${bridgeBase}/api/spools/w3/${encodeURIComponent(w3Id)}`,
        { cache: "no-store" }
      );

      const payload = await response.json().catch(() => ({}));

      if (!response.ok) {
        throw new Error(payload.detail || `HTTP ${response.status}`);
      }

      const hex = payload.color_hex || "#808080";
      const sku = payload.sku || "Non renseignée";
      const location = payload.storage_location || "Non renseigné";
      const emptyCount = Number(
        payload.empty_identical_spool_count || 0
      );
      const activeCount = Number(
        payload.active_identical_spool_count
        ?? payload.identical_spool_count
        ?? 0
      );
      const remainingPct = Number(payload.remaining_pct || 0);
      const currentEmpty = Boolean(payload.current_is_empty);

      const emptyInfo = emptyCount > 0
        ? `
          <div class="w3-empty-note">
            ${emptyCount} bobine${emptyCount > 1 ? "s" : ""}
            vide${emptyCount > 1 ? "s" : ""}
            exclue${emptyCount > 1 ? "s" : ""} du stock actif.
          </div>
        `
        : "";

      const statePill = currentEmpty
        ? `<span class="w3-state-pill is-empty">Bobine terminée</span>`
        : `<span class="w3-state-pill is-active">En stock</span>`;

      document.body.innerHTML = `
        <main class="w3-spool-shell">
          <div class="w3-spool-brandbar">
            <div class="w3-spool-logo">Wylyn3D</div>
            <div class="w3-spool-source">Stock live · Bambuddy</div>
          </div>

          <section class="w3-spool-card">
            <div class="w3-spool-hero">
              <div class="w3-spool-topline">
                <div class="w3-spool-eyebrow">
                  Bobine physique #${escapeHtml(payload.spool_id)}
                </div>
                ${statePill}
              </div>

              <h1 class="w3-spool-title">
                ${escapeHtml(payload.brand || "Filament")}
              </h1>

              <p class="w3-spool-subtitle">
                ${escapeHtml(payload.filament_type || "")}
              </p>

              <div class="w3-color-row">
                <div class="w3-color-dot"
                  style="background:${escapeHtml(hex)}"></div>
                <div class="w3-color-meta">
                  <strong>${escapeHtml(payload.color_name || "Couleur")}</strong>
                  <span>${escapeHtml(hex)}</span>
                </div>
              </div>

              <div class="w3-progress-wrap">
                <div class="w3-progress-head">
                  <span>Restant sur cette bobine</span>
                  <strong>${pct(remainingPct)}</strong>
                </div>

                <div class="w3-progress"
                  role="progressbar"
                  aria-valuemin="0"
                  aria-valuemax="100"
                  aria-valuenow="${escapeHtml(remainingPct)}">
                  <div class="w3-progress-bar"
                    style="width:${Math.max(0, Math.min(100, remainingPct))}%"></div>
                </div>

                <div class="w3-progress-foot">
                  ${grams(payload.current_remaining_g)}
                  sur ${grams(payload.nominal_weight_g)}
                </div>
              </div>
            </div>

            <div class="w3-stock">
              <div class="w3-stock-cell">
                <div class="w3-stock-label">Cette bobine</div>
                <div class="w3-stock-value">
                  ${grams(payload.current_remaining_g)}
                </div>
              </div>

              <div class="w3-stock-cell">
                <div class="w3-stock-label">Autres identiques</div>
                <div class="w3-stock-value">
                  ${grams(payload.other_remaining_g)}
                </div>
              </div>

              <div class="w3-stock-cell">
                <div class="w3-stock-label">Stock total</div>
                <div class="w3-stock-value w3-total">
                  ${grams(payload.total_remaining_g)}
                </div>
              </div>

              <div class="w3-stock-cell">
                <div class="w3-stock-label">Bobines actives</div>
                <div class="w3-stock-value">
                  ${escapeHtml(activeCount)}
                </div>
              </div>
            </div>

            ${emptyInfo}

            <div class="w3-details">
              <div class="w3-detail">
                <div class="w3-detail-label">Référence / SKU</div>
                <div class="w3-detail-value mono">${escapeHtml(sku)}</div>
              </div>

              <div class="w3-detail">
                <div class="w3-detail-label">Profil Bambuddy</div>
                <div class="w3-detail-value">
                  ${escapeHtml(
                    payload.slicer_filament_name
                    || payload.slicer_filament
                    || "—"
                  )}
                </div>
              </div>

              <div class="w3-detail">
                <div class="w3-detail-label">Emplacement</div>
                <div class="w3-detail-value">${escapeHtml(location)}</div>
              </div>

              <div class="w3-detail">
                <div class="w3-detail-label">Wylyn3D ID</div>
                <div class="w3-detail-value mono">${escapeHtml(payload.w3_id)}</div>
              </div>

              <div class="w3-detail">
                <div class="w3-detail-label">Bambuddy</div>
                <div class="w3-detail-value mono">#${escapeHtml(payload.spool_id)}</div>
              </div>
            </div>
          </section>

          <button class="w3-spool-refresh" id="w3-spool-refresh">
            Actualiser le stock
          </button>
        </main>
      `;

      document.getElementById("w3-spool-refresh")
        ?.addEventListener("click", loadCard);

    } catch (error) {
      document.body.innerHTML = `
        <main class="w3-spool-shell">
          <div class="w3-spool-brandbar">
            <div class="w3-spool-logo">Wylyn3D</div>
          </div>
          <section class="w3-spool-card">
            <div class="w3-spool-error">
              <h1>Bobine non disponible</h1>
              <p>${escapeHtml(error.message)}</p>
              <p><code>${escapeHtml(w3Id)}</code></p>
            </div>
          </section>
          <button class="w3-spool-refresh" id="w3-spool-refresh">
            Réessayer
          </button>
        </main>
      `;

      document.getElementById("w3-spool-refresh")
        ?.addEventListener("click", loadCard);
    }
  }

  loadCard();
})();
