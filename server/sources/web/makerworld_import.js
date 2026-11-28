"use strict";

// ============================================================
// WYLYN3D_MAKERWORLD_IMPORT_UI_V2
// Import dans Bambuddy uniquement.
// Aucun tranchage, aucune queue, aucune impression.
// ============================================================

let mwResolvedModelForImport = null;

const mwOriginalRenderResolvedModel =
  mwRenderResolvedModel;


function mwImportGetProfileId(instance) {
  if (
    !instance ||
    typeof instance !== "object"
  ) {
    return null;
  }

  const candidates = [
    instance.profileId,
    instance.profile_id,
    instance.profileID,
    instance.profile?.id,
  ];

  for (const candidate of candidates) {
    const value = Number(candidate);

    if (
      Number.isInteger(value) &&
      value > 0
    ) {
      return value;
    }
  }

  return null;
}


function mwImportGetProfileName(
  instance,
  profileId
) {
  const name = mwPickText(
    instance,
    [
      "title",
      "name",
      "profileName",
      "profile_name",
      "instanceName",
      "instance_name",
    ]
  );

  return name || `Profil #${profileId}`;
}


function mwImportBuildProfiles(data) {
  const instances = Array.isArray(
    data?.instances
  )
    ? data.instances
    : [];

  const profiles = [];

  for (const instance of instances) {
    const profileId =
      mwImportGetProfileId(instance);

    if (!profileId) {
      continue;
    }

    const alreadyPresent = profiles.some(
      (profile) =>
        profile.id === profileId
    );

    if (alreadyPresent) {
      continue;
    }

    profiles.push({
      id: profileId,
      name: mwImportGetProfileName(
        instance,
        profileId
      ),
    });
  }

  return profiles;
}


function mwImportSetButtonState() {
  const select =
    $("makerworldProfileSelect");

  const button =
    $("makerworldImportButton");

  if (!select || !button) {
    return;
  }

  const profileId = Number(
    select.value
  );

  button.disabled = !(
    Number.isInteger(profileId) &&
    profileId > 0
  );
}


function mwImportAddInterface(data) {
  const resultContainer =
    $("makerworldResult");

  if (!resultContainer) {
    return;
  }

  $("makerworldImportBox")?.remove();

  const profiles =
    mwImportBuildProfiles(data);

  const options = profiles
    .map((profile) => `
      <option value="${profile.id}">
        ${mwEscapeHtml(profile.name)}
        — #${profile.id}
      </option>
    `)
    .join("");

  const placeholder = profiles.length
    ? `
        <option
          value=""
          selected
          disabled
        >
          Choisis un profil…
        </option>
      `
    : `
        <option
          value=""
          selected
          disabled
        >
          Aucun profil importable
        </option>
      `;

  const box = document.createElement(
    "div"
  );

  box.id = "makerworldImportBox";
  box.className = "mw-info-card";
  box.style.marginTop = "20px";

  box.innerHTML = `
    <label
      class="mw-label"
      for="makerworldProfileSelect"
    >
      Profil à importer
    </label>

    <select
      id="makerworldProfileSelect"
      class="mw-url-input"
      style="width: 100%;"
    >
      ${placeholder}
      ${options}
    </select>

    <button
      id="makerworldImportButton"
      class="mw-primary-button"
      type="button"
      style="
        width: 100%;
        margin-top: 14px;
      "
      disabled
    >
      Importer dans Bambuddy
    </button>

    <p class="mw-safety-note">
      Sélectionne d’abord un profil.
      Le fichier sera seulement ajouté à la
      bibliothèque Bambuddy. Il ne sera ni
      tranché, ni mis en file, ni imprimé.
    </p>

    <div
      id="makerworldImportResult"
      class="mw-hidden"
    ></div>
  `;

  const technicalDetails =
    resultContainer.querySelector(
      ".mw-details"
    );

  if (technicalDetails) {
    technicalDetails.before(box);
  }
  else {
    resultContainer.appendChild(box);
  }

  const select =
    $("makerworldProfileSelect");

  const button =
    $("makerworldImportButton");

  select?.addEventListener(
    "change",
    mwImportSetButtonState
  );

  button?.addEventListener(
    "click",
    mwImportSelectedProfile
  );

  mwImportSetButtonState();
}


mwRenderResolvedModel = function(data) {
  mwResolvedModelForImport = data;

  mwOriginalRenderResolvedModel(data);
  mwImportAddInterface(data);
};


async function mwImportSelectedProfile() {
  const modelId = Number(
    mwResolvedModelForImport?.model_id
  );

  if (
    !Number.isInteger(modelId) ||
    modelId <= 0
  ) {
    showMessage(
      "Analyse d’abord un lien MakerWorld.",
      "error"
    );

    return;
  }

  const button =
    $("makerworldImportButton");

  const select =
    $("makerworldProfileSelect");

  const resultContainer =
    $("makerworldImportResult");

  const selectedProfileId =
    Number(select?.value);

  if (
    !Number.isInteger(selectedProfileId) ||
    selectedProfileId <= 0
  ) {
    showMessage(
      "Sélectionne un profil avant l’import.",
      "error"
    );

    mwImportSetButtonState();
    return;
  }

  if (!button) {
    return;
  }

  const payload = {
    model_id: modelId,
    profile_id: selectedProfileId,
  };

  button.disabled = true;
  button.textContent =
    "Import en cours…";

  if (resultContainer) {
    resultContainer.className = "";
    resultContainer.innerHTML = `
      <p class="mw-muted">
        Téléchargement du fichier et ajout
        à la bibliothèque Bambuddy…
      </p>
    `;
  }

  try {
    const result = await request(
      "/api/mobile/makerworld/import",
      {
        method: "POST",
        body: JSON.stringify(payload),
      }
    );

    const wasExisting = Boolean(
      result?.was_existing
    );

    if (resultContainer) {
      resultContainer.innerHTML = `
        <div class="mw-result">
          <div class="mw-result-title">
            ${
              wasExisting
                ? "Fichier déjà présent"
                : "Import terminé"
            }
          </div>

          <div class="mw-result-facts">
            <span>
              ${mwEscapeHtml(
                result?.filename ||
                "Fichier sans nom"
              )}
            </span>

            <span>
              Library #${mwEscapeHtml(
                result?.library_file_id ??
                "?"
              )}
            </span>

            <span>
              ${
                wasExisting
                  ? "Import existant réutilisé"
                  : "Nouveau fichier téléchargé"
              }
            </span>
          </div>
        </div>
      `;
    }

    showMessage(
      wasExisting
        ? "Le fichier était déjà présent dans Bambuddy."
        : "Fichier importé dans Bambuddy.",
      "success"
    );

    await mwLoadDashboard();
    
    window.mwEligibilityShowPreparation?.(
      result
    );
  }
  catch (error) {
    const message =
      error?.message ||
      "L’import MakerWorld a échoué.";

    if (resultContainer) {
      resultContainer.innerHTML = `
        <p class="mw-error-text">
          ${mwEscapeHtml(message)}
        </p>
      `;
    }

    showMessage(
      message,
      "error"
    );
  }
  finally {
    button.textContent =
      "Importer dans Bambuddy";

    mwImportSetButtonState();
  }
}