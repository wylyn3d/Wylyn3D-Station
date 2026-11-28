"use strict";

// ============================================================
// WYLYN3D_MAKERWORLD_GO_V1
// Un écran : profil + pipeline + GO.
// GO importe le 3MF puis vérifie son éligibilité.
// Il ne tranche pas encore et ne lance aucune impression.
// ============================================================

let mwGoBusy = false;


function mwGoInstallStyles() {
  if (document.getElementById("mwGoStyles")) {
    return;
  }

  const style = document.createElement("style");
  style.id = "mwGoStyles";
  style.textContent = `
    #makerworldImportBox,
    #makerworldImportResult,
    #makerworldEligibilityBox,
    #makerworldEligibilityResult,
    .wylyn-preflight-v6a-banner {
      padding: 10px 14px;
      margin-bottom: 10px;
      border-radius: 10px;
      background: rgba(85, 213, 138, .12);
      border: 1px solid rgba(85, 213, 138, .3);
      word-break: break-word;
    }

    .wylyn-preflight-v6a-summary {
      display: flex;
      flex-direction: column;
      gap: 8px;
      margin-bottom: 12px;
      min-width: 0;
    }

    .wylyn-preflight-v6a-row {
      display: flex;
      flex-wrap: wrap;
      gap: 4px 10px;
      min-width: 0;
    }

    .wylyn-preflight-v6a-row > strong {
      flex: 0 0 auto;
      color: #9fb0c0;
    }

    .wylyn-preflight-v6a-row > span {
      flex: 1 1 auto;
      min-width: 0;
      word-break: break-word;
      overflow-wrap: anywhere;
    }

    .wylyn-preflight-v6a-checks {
      display: flex;
      flex-direction: column;
      gap: 8px;
      min-width: 0;
    }

    .wylyn-preflight-v6a-check {
      padding: 8px 10px;
      border-radius: 8px;
      min-width: 0;
      word-break: break-word;
    }

    .wylyn-preflight-v6a-check.ok {
      background: rgba(85, 213, 138, .1);
    }

    .wylyn-preflight-v6a-check.bad {
      background: rgba(228, 76, 76, .1);
    }

    .wylyn-preflight-v6a-bed-confirm {
      display: flex;
      align-items: flex-start;
      gap: 8px;
      min-width: 0;
      word-break: break-word;
    }

    .wylyn-preflight-v6a-refresh {
      width: 100%;
      min-height: 44px;
    }
    .mw-go-card,
    .mw-go-result {
      width: 100% !important;
      max-width: none !important;
      min-width: 0 !important;
      box-sizing: border-box !important;
    }

    .mw-go-grid {
      display: grid;
      grid-template-columns: minmax(0, 1fr);
      gap: 14px;
      width: 100%;
      min-width: 0;
    }

    .mw-go-field {
      min-width: 0;
    }

    .mw-go-field select {
      display: block;
      width: 100% !important;
      max-width: 100% !important;
      min-width: 0 !important;
      box-sizing: border-box !important;
    }

    .mw-go-result {
      margin-top: 18px;
    }

    .mw-go-status,
    .mw-go-report,
    .mw-go-warning,
    .mw-go-error {
      width: 100%;
      min-width: 0;
      box-sizing: border-box;
      padding: 16px;
      border-radius: 16px;
      overflow-wrap: anywhere;
      word-break: break-word;
      text-align: left;
    }

    .mw-go-status {
      border: 1px solid rgba(120, 160, 210, 0.45);
      background: rgba(75, 110, 155, 0.13);
    }

    .mw-go-report {
      border: 1px solid rgba(40, 185, 105, 0.55);
      background: rgba(20, 105, 60, 0.22);
    }

    .mw-go-report.is-blocked,
    .mw-go-error {
      border-color: rgba(210, 85, 85, 0.65);
      background: rgba(125, 35, 40, 0.25);
    }

    .mw-go-warning {
      margin-top: 12px;
      border: 1px solid rgba(230, 190, 80, 0.55);
      background: rgba(130, 100, 20, 0.18);
    }

    .mw-go-title {
      margin: 0 0 12px;
      font-size: clamp(1.25rem, 5vw, 1.75rem);
      line-height: 1.15;
      overflow-wrap: normal;
      word-break: normal;
      text-align: left;
    }

    .mw-go-facts {
      display: flex;
      flex-wrap: wrap;
      gap: 8px;
      margin: 0 0 12px;
    }

    .mw-go-facts span {
      display: inline-flex;
      max-width: 100%;
      padding: 7px 11px;
      border-radius: 999px;
      background: rgba(255, 255, 255, 0.08);
      overflow-wrap: anywhere;
      word-break: break-word;
    }

    .mw-go-report ul {
      margin: 10px 0 0;
      padding-left: 1.25rem;
    }

    .mw-go-report li {
      margin: 8px 0;
      overflow-wrap: anywhere;
      word-break: break-word;
    }

    .mw-go-report details {
      width: 100%;
      min-width: 0;
      margin-top: 16px;
    }

    .mw-go-report pre {
      width: 100%;
      max-width: 100%;
      min-width: 0;
      box-sizing: border-box;
      white-space: pre-wrap;
      overflow-wrap: anywhere;
      word-break: break-word;
      overflow-x: auto;
    }

    @media (min-width: 760px) {
      .mw-go-grid {
        grid-template-columns:
          minmax(0, 1fr)
          minmax(0, 1fr);
      }
    }
  `;

  document.head.appendChild(style);
}


function mwGoIssueText(issue) {
  const labels = {
    printer_not_set:
      "Aucune imprimante n’est configurée",
    printer_not_found:
      "L’imprimante configurée est introuvable",
    printer_disabled:
      "L’imprimante est désactivée",
    printer_offline:
      "L’imprimante est hors ligne",
    filament_type_mismatch:
      "Le type de filament ne correspond pas",
    filament_color_mismatch:
      "La couleur du filament ne correspond pas",
    ams_slot_missing:
      "Un emplacement AMS requis est manquant",
    no_class_matches:
      "Aucune imprimante ne correspond à cette classe",
    class_not_set:
      "Aucune classe d’imprimante n’est configurée",
  };

  const label =
    labels[issue?.kind] ||
    issue?.kind ||
    "Problème non identifié";

  const details = [];

  if (
    issue?.slot_index !== null &&
    issue?.slot_index !== undefined
  ) {
    details.push(`index ${issue.slot_index}`);
  }

  if (issue?.actual) {
    details.push(`détecté : ${issue.actual}`);
  }

  return details.length
    ? `${label} (${details.join(" · ")})`
    : label;
}


function mwGoRenderReport(report, importResult) {
  const issues = Array.isArray(report?.issues)
    ? report.issues
    : [];

  const unverified = issues.filter(
    (issue) => issue?.kind === "filament_unverified"
  );

  const blockingOrUseful = issues.filter(
    (issue) => issue?.kind !== "filament_unverified"
  );

  const target =
    report?.target_printer_name ||
    report?.target_model_class ||
    "Imprimante cible";

  const filename =
    importResult?.filename ||
    "Fichier importé";

  return `
    <div class="mw-go-report ${report?.ok ? "" : "is-blocked"}">
      <h3 class="mw-go-title">
        ${
          report?.ok
            ? "Préparation compatible"
            : "Préparation bloquée"
        }
      </h3>

      <div class="mw-go-facts">
        <span>${mwEscapeHtml(filename)}</span>
        <span>${mwEscapeHtml(target)}</span>
        <span>
          ${
            importResult?.was_existing
              ? "Fichier Bambuddy réutilisé"
              : "Fichier importé dans Bambuddy"
          }
        </span>
      </div>

      ${
        blockingOrUseful.length
          ? `
              <ul>
                ${blockingOrUseful
                  .map(
                    (issue) => `
                      <li>
                        ${mwEscapeHtml(
                          mwGoIssueText(issue)
                        )}
                      </li>
                    `
                  )
                  .join("")}
              </ul>
            `
          : `
              <p>
                Aucun problème bloquant détecté.
              </p>
            `
      }

      ${
        unverified.length
          ? `
              <div class="mw-go-warning">
                <strong>
                  Vérification filament partielle
                </strong>
                <p>
                  ${unverified.length}
                  ${
                    unverified.length > 1
                      ? "références de profils Bambu n’ont"
                      : "référence de profil Bambu n’a"
                  }
                  pas encore pu être rapprochée de
                  l’inventaire. Ce ne sont pas forcément
                  des emplacements physiques de l’AMS.
                </p>
              </div>
            `
          : ""
      }

      <details>
        <summary>Voir le rapport technique</summary>
        <pre>${mwEscapeHtml(
          JSON.stringify(report, null, 2)
        )}</pre>
      </details>
    </div>
  `;
}


function mwGoProfileIds(instance) {
  if (
    !instance ||
    typeof instance !== "object"
  ) {
    return [];
  }

  return [
    instance.id,
    instance.profileId,
    instance.profile_id,
    instance.profileID,
    instance.profile?.id,
  ]
    .map((value) => Number(value))
    .filter(
      (value) =>
        Number.isInteger(value) &&
        value > 0
    );
}


function mwGoSelectedInstance() {
  const profileId = Number(
    $("makerworldProfileSelect")?.value
  );

  if (
    !Number.isInteger(profileId) ||
    profileId <= 0
  ) {
    return null;
  }

  const lists = [
    mwResolvedModelForImport?.instances,
    mwResolvedModelForImport?.design?.instances,
    mwResolvedModelForImport?.data?.instances,
    mwResolvedModelForImport?.profiles,
  ];

  const matchingInstances = [];

  for (const list of lists) {
    if (!Array.isArray(list)) {
      continue;
    }

    for (const instance of list) {
      if (
        !mwGoProfileIds(instance)
          .includes(profileId)
      ) {
        continue;
      }

      if (
        !matchingInstances.includes(
          instance
        )
      ) {
        matchingInstances.push(
          instance
        );
      }
    }
  }

  if (!matchingInstances.length) {
    return null;
  }

  matchingInstances.sort(
    (left, right) => {
      const rightPlateCount =
        mwGoPlateList(right).length;

      const leftPlateCount =
        mwGoPlateList(left).length;

      if (
        rightPlateCount !==
        leftPlateCount
      ) {
        return (
          rightPlateCount -
          leftPlateCount
        );
      }

      const rightKeys =
        Object.keys(right || {}).length;

      const leftKeys =
        Object.keys(left || {}).length;

      return rightKeys - leftKeys;
    }
  );

  return matchingInstances[0];
}

function mwGoPlateList(instance) {
  const candidates = [
    instance?.extention?.modelInfo?.plates,
    instance?.extension?.modelInfo?.plates,
    instance?.modelInfo?.plates,
    instance?.model_info?.plates,
    instance?.plates,
  ];

  const rawPlates = candidates.find(
    (candidate) =>
      Array.isArray(candidate)
  );

  if (!rawPlates) {
    return [];
  }

  return rawPlates
    .map((plate, position) => {
      const index = Number(
        plate?.index ??
        plate?.plate ??
        plate?.plate_index ??
        position + 1
      );

      if (
        !Number.isInteger(index) ||
        index <= 0
      ) {
        return null;
      }

      return {
        index,
        name:
          String(plate?.name || "").trim(),
        prediction:
          Number(plate?.prediction),
        weight:
          Number(plate?.weight),
      };
    })
    .filter(Boolean)
    .sort(
      (left, right) =>
        left.index - right.index
    );
}


function mwGoDurationLabel(seconds) {
  if (
    !Number.isFinite(seconds) ||
    seconds <= 0
  ) {
    return "";
  }

  const totalMinutes =
    Math.max(1, Math.round(seconds / 60));

  const hours =
    Math.floor(totalMinutes / 60);

  const minutes =
    totalMinutes % 60;

  if (!hours) {
    return `${minutes} min`;
  }

  if (!minutes) {
    return `${hours} h`;
  }

  return `${hours} h ${minutes} min`;
}


function mwGoPlateLabel(plate) {
  const details = [];

  if (plate.name) {
    details.push(plate.name);
  }

  const duration =
    mwGoDurationLabel(
      plate.prediction
    );

  if (duration) {
    details.push(duration);
  }

  if (
    Number.isFinite(plate.weight) &&
    plate.weight > 0
  ) {
    details.push(
      `${Math.round(plate.weight)} g`
    );
  }

  return (
    `Plateau n°${plate.index}` +
    (
      details.length
        ? ` — ${details.join(" · ")}`
        : ""
    )
  );
}


function mwGoRefreshPlateSelector() {
  const field =
    $("makerworldPlateField");

  const select =
    $("makerworldPlateSelect");

  if (!field || !select) {
    return;
  }

  const instance =
    mwGoSelectedInstance();

  const plates =
    mwGoPlateList(instance);

  if (plates.length <= 1) {
    const plateIndex =
      plates[0]?.index || 1;

    select.innerHTML = `
      <option value="${plateIndex}">
        Plateau n°${plateIndex}
      </option>
    `;

    select.value =
      String(plateIndex);

    field.hidden = true;
    return;
  }

  const profileId = Number(
    $("makerworldProfileSelect")?.value
  );

  const storageKey =
    `wylyn3d.lastPlate.${profileId}`;

  const rememberedPlate = Number(
    localStorage.getItem(storageKey)
  );

  select.innerHTML = `
    ${plates
      .map(
        (plate) => `
          <option value="${plate.index}">
            ${mwEscapeHtml(
              mwGoPlateLabel(plate)
            )}
          </option>
        `
      )
      .join("")}

    <option value="0">
      Tous les plateaux (${plates.length})
    </option>
  `;

  const validValues = new Set([
    0,
    ...plates.map(
      (plate) => plate.index
    ),
  ]);

  select.value = String(
    validValues.has(rememberedPlate)
      ? rememberedPlate
      : plates[0].index
  );

  field.hidden = false;
}


function mwGoSelectedPlate() {
  const value = Number(
    $("makerworldPlateSelect")?.value
  );

  return (
    Number.isInteger(value) &&
    value >= 0
  )
    ? value
    : 1;
}


function mwGoSetButtonState() {
  const profileSelect =
    $("makerworldProfileSelect");
  const pipelineSelect =
    $("makerworldPipelineSelect");
  const button =
    $("makerworldGoButton");

  if (!button) {
    return;
  }

  const profileId = Number(
    profileSelect?.value
  );
  const pipelineId = Number(
    pipelineSelect?.value
  );

  const selectedPlate =
    mwGoSelectedPlate();

  button.disabled =
    mwGoBusy ||
    !Number.isInteger(profileId) ||
    profileId <= 0 ||
    !Number.isInteger(pipelineId) ||
    pipelineId <= 0;
}


async function mwGoLoadPipelines(select) {
  try {
    const data = await request(
      "/api/mobile/pipelines"
    );

    const pipelines = normalizeList(
      data,
      ["pipelines"]
    );

    if (!pipelines.length) {
      select.innerHTML = `
        <option value="">
          Aucun pipeline disponible
        </option>
      `;
      return;
    }

    const lastPipelineId = Number(
      localStorage.getItem(
        "wylyn3d.lastPipelineId"
      )
    );

    select.innerHTML = `
      <option value="" disabled>
        Choisis un pipeline…
      </option>
      ${pipelines
        .map(
          (pipeline) => `
            <option value="${pipeline.id}">
              ${mwEscapeHtml(
                pipeline.name ||
                `Pipeline #${pipeline.id}`
              )}
            </option>
          `
        )
        .join("")}
    `;

    const rememberedExists = pipelines.some(
      (pipeline) =>
        Number(pipeline.id) === lastPipelineId
    );

    if (rememberedExists) {
      select.value = String(lastPipelineId);
    }
    else if (pipelines.length === 1) {
      select.value = String(pipelines[0].id);
    }
    else {
      select.value = "";
    }

    select.disabled = false;
  }
  catch (error) {
    select.innerHTML = `
      <option value="">
        Pipelines indisponibles
      </option>
    `;

    showMessage(
      error?.message ||
      "Impossible de charger les pipelines.",
      "error"
    );
  }
  finally {
    mwGoSetButtonState();
  }
}


async function mwGoSleep(milliseconds) {
  return new Promise(
    (resolve) =>
      window.setTimeout(resolve, milliseconds)
  );
}


function mwGoJobStatus(job) {
  return String(
    job?.status ||
    job?.state ||
    job?.phase ||
    ""
  )
    .trim()
    .toLowerCase();
}


function mwGoStatusLabel(status) {
  const labels = {
    pending: "en attente",
    queued: "en attente",
    running: "en cours",
    slicing: "tranchage en cours",
    processing: "traitement en cours",
    completed: "terminé",
    complete: "terminé",
    succeeded: "terminé",
    success: "terminé",
    done: "terminé",
    finished: "terminé",
    failed: "échec",
    error: "erreur",
    cancelled: "annulé",
    canceled: "annulé",
  };

  return labels[status] || status;
}


function mwGoJobProgress(job) {
  const candidates = [
    job?.progress,
    job?.progress_percent,
    job?.percent,
    job?.percentage,
  ];

  for (const candidate of candidates) {
    const value = Number(candidate);

    if (Number.isFinite(value)) {
      return Math.max(
        0,
        Math.min(100, Math.round(value))
      );
    }
  }

  return null;
}


async function mwGoPollSliceJob(
  jobId,
  resultContainer
) {
  const successStatuses = new Set([
    "completed",
    "complete",
    "succeeded",
    "success",
    "done",
    "finished",
  ]);

  const failureStatuses = new Set([
    "failed",
    "error",
    "cancelled",
    "canceled",
  ]);

  const startedAt = Date.now();
  const maximumDurationMs =
    15 * 60 * 1000;

  let lastJob = null;
  let transientErrors = 0;

  while (
    Date.now() - startedAt <
    maximumDurationMs
  ) {
    try {
      lastJob = await request(
        `/api/mobile/slice-jobs/${jobId}`
      );

      transientErrors = 0;
    }
    catch (error) {
      transientErrors += 1;

      if (transientErrors >= 5) {
        throw error;
      }

      await mwGoSleep(2000);
      continue;
    }

    const status =
      mwGoJobStatus(lastJob);

    const progress =
      mwGoJobProgress(lastJob);

    resultContainer.innerHTML = `
      <div class="mw-go-status">
        3/3 — Tranchage dans Bambuddy…
        ${
          progress !== null && progress > 0
            ? `<strong>${progress} %</strong>`
            : ""
        }
        ${
          status
            ? `<small>État : ${mwEscapeHtml(
                mwGoStatusLabel(status)
              )}</small>`
            : ""
        }
      </div>
    `;

    if (successStatuses.has(status)) {
      return {
        terminal: true,
        success: true,
        timed_out: false,
        job: lastJob,
      };
    }

    if (failureStatuses.has(status)) {
      return {
        terminal: true,
        success: false,
        timed_out: false,
        job: lastJob,
      };
    }

    await mwGoSleep(2000);
  }

  return {
    terminal: false,
    success: false,
    timed_out: true,
    job: lastJob,
  };
}


function mwGoRenderPrepared(
  report,
  importResult,
  prepareResult,
  jobOutcome
) {
  const issues = Array.isArray(report?.issues)
    ? report.issues
    : [];

  const unverified = issues.filter(
    (issue) =>
      issue?.kind === "filament_unverified"
  );

  const target =
    report?.target_printer_name ||
    report?.target_model_class ||
    "Imprimante cible";

  const filename =
    importResult?.filename ||
    "Fichier importé";

  const job =
    jobOutcome?.job || {};

  const status =
    mwGoJobStatus(job) ||
    (
      jobOutcome?.timed_out
        ? "toujours en cours"
        : "terminé"
    );

  const isSuccess =
    Boolean(jobOutcome?.success);

  const isTimedOut =
    Boolean(jobOutcome?.timed_out);

  const title = isSuccess
    ? "Fichier préparé"
    : (
        isTimedOut
          ? "Tranchage toujours en cours"
          : "Échec du tranchage"
      );

  const explanation = isSuccess
    ? (
        "Le fichier a été tranché et enregistré " +
        "dans Bambuddy. Aucune impression n’a été lancée."
      )
    : (
        isTimedOut
          ? (
              "Bambuddy travaille encore. Le tranchage " +
              "continue sur le serveur et aucune impression " +
              "n’a été lancée."
            )
          : (
              "Bambuddy n’a pas réussi à terminer le " +
              "tranchage. Aucune impression n’a été lancée."
            )
      );

  return `
    <div
      class="mw-go-report ${
        isSuccess || isTimedOut
          ? ""
          : "is-blocked"
      }"
    >
      <h3 class="mw-go-title">
        ${mwEscapeHtml(title)}
      </h3>

      <div class="mw-go-facts">
        <span>${mwEscapeHtml(filename)}</span>
        <span>${mwEscapeHtml(target)}</span>
        <span>
          ${mwEscapeHtml(
            prepareResult?.pipeline_name ||
            "Configuration sélectionnée"
          )}
        </span>
        <span>
          ${
            Number(prepareResult?.plate) === 0
              ? "Tous les plateaux"
              : `Plateau n°${
                  Number(prepareResult?.plate) || 1
                }`
          }
        </span>

        <span>
          État : ${mwEscapeHtml(
            mwGoStatusLabel(status)
          )}
        </span>
      </div>

      <p>${mwEscapeHtml(explanation)}</p>

      ${
        unverified.length
          ? `
              <div class="mw-go-warning">
                <strong>
                  Vérification filament partielle
                </strong>
                <p>
                  ${unverified.length}
                  ${
                    unverified.length > 1
                      ? "références de profils Bambu n’ont"
                      : "référence de profil Bambu n’a"
                  }
                  pas encore pu être rapprochée de
                  l’inventaire.
                </p>
              </div>
            `
          : ""
      }

      <details>
        <summary>Voir les données techniques</summary>
        <pre>${mwEscapeHtml(
          JSON.stringify(
            {
              eligibility: report,
              import: importResult,
              preparation: prepareResult,
              slice_job: jobOutcome,
            },
            null,
            2
          )
        )}</pre>
      </details>
    </div>
  `;
}


async function mwGoRun() {
  const modelId = Number(
    mwResolvedModelForImport?.model_id
  );

  const profileSelect =
    $("makerworldProfileSelect");

  const pipelineSelect =
    $("makerworldPipelineSelect");

  const button =
    $("makerworldGoButton");

  const resultContainer =
    $("makerworldGoResult");

  const profileId = Number(
    profileSelect?.value
  );

  const pipelineId = Number(
    pipelineSelect?.value
  );

  const selectedPlate =
    mwGoSelectedPlate();

  if (
    !Number.isInteger(modelId) ||
    modelId <= 0 ||
    !Number.isInteger(profileId) ||
    profileId <= 0 ||
    !Number.isInteger(pipelineId) ||
    pipelineId <= 0
  ) {
    showMessage(
      "Choisis un profil et une configuration de préparation.",
      "error"
    );

    mwGoSetButtonState();
    return;
  }

  localStorage.setItem(
    "wylyn3d.lastPipelineId",
    String(pipelineId)
  );

  mwGoBusy = true;
  mwGoSetButtonState();

  profileSelect.disabled = true;
  pipelineSelect.disabled = true;

  button.textContent =
    "Préparation en cours…";

  resultContainer.className =
    "mw-go-result";

  resultContainer.innerHTML = `
    <div class="mw-go-status">
      1/3 — Import du profil dans Bambuddy…
    </div>
  `;

  try {
    const importResult = await request(
      "/api/mobile/makerworld/import",
      {
        method: "POST",
        body: JSON.stringify({
          model_id: modelId,
          profile_id: profileId,
        }),
      }
    );

    const libraryFileId = Number(
      importResult?.library_file_id
    );

    if (
      !Number.isInteger(libraryFileId) ||
      libraryFileId <= 0
    ) {
      throw new Error(
        "Bambuddy n’a pas renvoyé de fichier valide."
      );
    }

    
// WYLYN3D_MODEL_THUMBNAIL_V1
if (
  typeof window.wylynSetModelThumbnail ===
    "function"
) {
  window.wylynSetModelThumbnail(
    libraryFileId
  );
}

resultContainer.innerHTML = `
      <div class="mw-go-status">
        2/3 — Vérification de l’imprimante,
        de l’AMS et des filaments…
      </div>
    `;

    const report = await request(
      (
        "/api/mobile/pipelines/" +
        `${pipelineId}/check-eligibility`
      ),
      {
        method: "POST",
        body: JSON.stringify({
          source_library_file_id:
            libraryFileId,
        }),
      }
    );

    if (!report?.ok) {
      resultContainer.innerHTML =
        mwGoRenderReport(
          report,
          importResult
        );

      showMessage(
        "Le fichier a été importé, mais la préparation est bloquée.",
        "error"
      );

      await mwLoadDashboard();
      return;
    }

    resultContainer.innerHTML = `
      <div class="mw-go-status">
        3/3 — Démarrage du tranchage dans Bambuddy…
      </div>
    `;

    const prepareResult = await request(
      (
        "/api/mobile/pipelines/" +
        `${pipelineId}/prepare`
      ),
      {
        method: "POST",
        body: JSON.stringify({
          source_library_file_id:
            libraryFileId,
          plate: selectedPlate,
        }),
      }
    );

    const jobId = Number(
      prepareResult?.job_id ||
      prepareResult?.slice_job_id ||
      prepareResult?.id
    );

    if (
      !Number.isInteger(jobId) ||
      jobId <= 0
    ) {
      throw new Error(
        "Bambuddy a accepté le tranchage, mais n’a pas renvoyé son identifiant."
      );
    }

    const jobOutcome =
      await mwGoPollSliceJob(
        jobId,
        resultContainer
      );

    resultContainer.innerHTML =
      mwGoRenderPrepared(
        report,
        importResult,
        prepareResult,
        jobOutcome
      );

    if (jobOutcome.success) {
      showMessage(
        "Fichier préparé dans Bambuddy. Aucune impression lancée.",
        "success"
      );
    }
    else if (jobOutcome.timed_out) {
      showMessage(
        "Le tranchage continue dans Bambuddy. Aucune impression lancée.",
        "success"
      );
    }
    else {
      const jobMessage =
        jobOutcome?.job?.error_message ||
        jobOutcome?.job?.error ||
        "Le tranchage a échoué.";

      showMessage(
        String(jobMessage),
        "error"
      );
    }

    await mwLoadDashboard();
  }
  catch (error) {
    const message =
      error?.message ||
      "L’import ou la préparation a échoué.";

    resultContainer.innerHTML = `
      <div class="mw-go-error">
        <strong>Préparation interrompue</strong>
        <p>${mwEscapeHtml(message)}</p>
        <p>
          Modifie le profil ou la configuration,
          puis relance la préparation.
        </p>
        <p>
          Aucune impression n’a été lancée.
        </p>
      </div>
    `;

    showMessage(message, "error");
  }
  finally {
    mwGoBusy = false;

    profileSelect.disabled = false;
    pipelineSelect.disabled = false;

    button.textContent =
      "Importer et préparer";

    mwGoSetButtonState();
  }
}


mwImportSetButtonState = mwGoSetButtonState;


mwImportAddInterface = function(data) {
  mwGoInstallStyles();

  const resultContainer =
    $("makerworldResult");

  if (!resultContainer) {
    return;
  }

  $("makerworldImportBox")?.remove();
  $("makerworldEligibilityBox")?.remove();

  const profiles =
    mwImportBuildProfiles(data);

  const profileOptions = profiles
    .map(
      (profile) => `
        <option value="${profile.id}">
          ${mwEscapeHtml(profile.name)}
          — #${profile.id}
        </option>
      `
    )
    .join("");

  const box = document.createElement("div");
  box.id = "makerworldImportBox";
  box.className = "mw-info-card mw-go-card";
  box.style.marginTop = "20px";

  box.innerHTML = `
    <h3>Importer et préparer depuis MakerWorld</h3>

    <div class="mw-go-grid">
      <div class="mw-go-field">
        <label
          class="mw-label"
          for="makerworldProfileSelect"
        >
          Profil d’impression
        </label>

        <select
          id="makerworldProfileSelect"
          class="mw-url-input"
        >
          <option value="" disabled>
            Choisis un profil…
          </option>
          ${profileOptions}
        </select>
      </div>

      <div class="mw-go-field">
        <label
          class="mw-label"
          for="makerworldPipelineSelect"
        >
          Configuration de préparation
        </label>

        <select
          id="makerworldPipelineSelect"
          class="mw-url-input"
          disabled
        >
          <option value="">
            Chargement des pipelines…
          </option>
        </select>
      </div>

      <div
        id="makerworldPlateField"
        class="mw-go-field"
        style="grid-column: 1 / -1;"
        hidden
      >
        <label
          class="mw-label"
          for="makerworldPlateSelect"
        >
          Plateau à préparer
        </label>

        <select
          id="makerworldPlateSelect"
          class="mw-url-input"
        >
          <option value="1">
            Plateau 1
          </option>
        </select>
      </div>
    </div>

    <button
      id="makerworldGoButton"
      class="mw-primary-button"
      type="button"
      style="width: 100%; margin-top: 16px;"
      disabled
    >
      Importer et préparer
    </button>

    <p class="mw-safety-note">
      Cette action importe le profil, vérifie
      l’imprimante, l’AMS et les filaments,
      puis tranche le fichier dans Bambuddy.
      Aucune impression n’est lancée.
    </p>

    <div
      id="makerworldGoResult"
      class="mw-hidden mw-go-result"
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

  const profileSelect =
    $("makerworldProfileSelect");
  const pipelineSelect =
    $("makerworldPipelineSelect");
  const button =
    $("makerworldGoButton");

  if (profiles.length === 1) {
    profileSelect.value =
      String(profiles[0].id);
  }
  else {
    profileSelect.value = "";
  }

  profileSelect?.addEventListener(
    "change",
    () => {
      mwGoRefreshPlateSelector();
      mwGoSetButtonState();
    }
  );

  pipelineSelect?.addEventListener(
    "change",
    mwGoSetButtonState
  );

  button?.addEventListener(
    "click",
    mwGoRun
  );

  mwGoRefreshPlateSelector();
  mwGoLoadPipelines(pipelineSelect);
  mwGoSetButtonState();
};

// ============================================================
// WYLYN3D_RECENT_IMPORTS_PREPARE_V1
// Préparation directe depuis les imports récents.
// Vérification + tranchage uniquement.
// Aucun appel à /run, /print ou /queue.
// ============================================================

const mwRecentImportsByToken = new Map();


function mwRecentInstallStyles() {
  if (
    document.getElementById(
      "mwRecentPrepareStyles"
    )
  ) {
    return;
  }

  const style =
    document.createElement("style");

  style.id =
    "mwRecentPrepareStyles";

  style.textContent = `
    .mw-recent-card {
      gap: 10px;
      min-width: 0;
      overflow-wrap: anywhere;
    }

    .mw-recent-card strong {
      overflow-wrap: anywhere;
      word-break: break-word;
    }

    .mw-recent-actions {
      display: flex;
      flex-wrap: wrap;
      gap: 10px;
      width: 100%;
      margin-top: 6px;
    }

    .mw-recent-prepare-button {
      width: 100%;
      min-height: 48px;
      padding: 11px 16px;
      border: 1px solid
        rgba(35, 190, 100, 0.7);
      border-radius: 14px;
      background:
        rgba(25, 135, 75, 0.22);
      color: inherit;
      font: inherit;
      font-weight: 700;
      cursor: pointer;
    }

    .mw-recent-prepare-button:disabled {
      cursor: wait;
      opacity: 0.65;
    }

    .mw-recent-panel {
      display: flex;
      flex-direction: column;
      gap: 14px;
      width: 100%;
      min-width: 0;
      margin-top: 10px;
      padding-top: 14px;
      border-top: 1px solid
        rgba(120, 140, 170, 0.3);
      box-sizing: border-box;
    }

    .mw-recent-panel[hidden] {
      display: none !important;
    }

    .mw-recent-panel select,
    .mw-recent-panel input {
      display: block;
      width: 100%;
      min-width: 0;
      max-width: 100%;
      box-sizing: border-box;
    }

    .mw-recent-result {
      width: 100%;
      min-width: 0;
      box-sizing: border-box;
      overflow-wrap: anywhere;
    }

    .mw-recent-help {
      margin: 0;
      opacity: 0.78;
      font-size: 0.92em;
    }
  `;

  document.head.appendChild(style);
}


function mwRecentPositiveInteger(
  item,
  keys
) {
  for (const key of keys) {
    const value = Number(item?.[key]);

    if (
      Number.isInteger(value) &&
      value > 0
    ) {
      return value;
    }
  }

  return null;
}


function mwRecentFileId(item) {
  return mwRecentPositiveInteger(
    item,
    [
      "library_file_id",
      "libraryFileId",
      "file_id",
      "fileId",
      "bambuddy_file_id",
      "bambuddyFileId",
      "id",
    ]
  );
}


function mwRecentModelId(item) {
  return mwRecentPositiveInteger(
    item,
    [
      "model_id",
      "modelId",
      "makerworld_model_id",
      "makerworldModelId",
      "design_id",
      "designId",
    ]
  );
}


function mwRecentProfileId(item) {
  return mwRecentPositiveInteger(
    item,
    [
      "profile_id",
      "profileId",
      "makerworld_profile_id",
      "makerworldProfileId",
      "instance_id",
      "instanceId",
    ]
  );
}


function mwRecentSourceUrl(item) {
  const keys = [
    "source_url",
    "sourceUrl",
    "makerworld_url",
    "makerworldUrl",
    "url",
    "model_url",
    "modelUrl",
  ];

  for (const key of keys) {
    const value = item?.[key];

    if (
      typeof value === "string" &&
      value.trim()
    ) {
      return value.trim();
    }
  }

  const modelId =
    mwRecentModelId(item);

  const profileId =
    mwRecentProfileId(item);

  if (!modelId) {
    return "";
  }

  const base =
    `https://makerworld.com/models/${modelId}`;

  return profileId
    ? (
        base +
        `?from=search#profileId-${profileId}`
      )
    : base;
}


function mwRecentFilename(item) {
  return (
    item?.filename ||
    item?.file_name ||
    item?.name ||
    "Fichier sans nom"
  );
}


function mwRecentDate(item) {
  const raw =
    item?.created_at ||
    item?.createdAt ||
    item?.imported_at ||
    item?.importedAt ||
    item?.updated_at ||
    item?.updatedAt;

  if (!raw) {
    return "Date inconnue";
  }

  const date = new Date(raw);

  return Number.isNaN(date.getTime())
    ? String(raw)
    : date.toLocaleString("fr-FR");
}


function mwRecentFindInstance(
  data,
  profileId
) {
  const lists = [
    data?.instances,
    data?.design?.instances,
    data?.data?.instances,
    data?.profiles,
  ];

  const candidates = [];

  for (const list of lists) {
    if (!Array.isArray(list)) {
      continue;
    }

    for (const instance of list) {
      if (
        profileId &&
        !mwGoProfileIds(instance)
          .includes(profileId)
      ) {
        continue;
      }

      if (!candidates.includes(instance)) {
        candidates.push(instance);
      }
    }
  }

  if (!candidates.length) {
    return null;
  }

  candidates.sort(
    (left, right) =>
      (
        mwGoPlateList(right).length -
        mwGoPlateList(left).length
      )
  );

  return candidates[0];
}


async function mwRecentResolveMetadata(item) {
  const url =
    mwRecentSourceUrl(item);

  if (!url) {
    return null;
  }

  try {
    return await request(
      "/api/mobile/makerworld/resolve",
      {
        method: "POST",
        body: JSON.stringify({
          url,
        }),
      }
    );
  }
  catch (error) {
    console.warn(
      "Métadonnées MakerWorld indisponibles",
      error
    );

    return null;
  }
}


function mwRecentPipelineOptions(
  pipelines
) {
  return pipelines
    .map(
      (pipeline) => `
        <option value="${pipeline.id}">
          ${mwEscapeHtml(
            pipeline.name ||
            `Configuration #${pipeline.id}`
          )}
        </option>
      `
    )
    .join("");
}


function mwRecentPlateOptions(
  plates
) {
  return `
    ${plates
      .map(
        (plate) => `
          <option value="${plate.index}">
            ${mwEscapeHtml(
              mwGoPlateLabel(plate)
            )}
          </option>
        `
      )
      .join("")}

    <option value="0">
      Tous les plateaux (${plates.length})
    </option>
  `;
}


function mwRecentManualPlateOptions() {
  return `
    ${Array.from(
      {length: 20},
      (_, index) => index + 1
    )
      .map(
        (plateNumber) => `
          <option value="${plateNumber}">
            Plateau n°${plateNumber}
          </option>
        `
      )
      .join("")}

    <option value="0">
      Tous les plateaux
    </option>
  `;
}


function mwRecentCloseOtherPanels(
  currentToken
) {
  document
    .querySelectorAll(
      ".mw-recent-panel"
    )
    .forEach((panel) => {
      if (
        panel.dataset.token !==
        currentToken
      ) {
        panel.hidden = true;
      }
    });
}


async function mwRecentOpenPanel(
  token
) {
  const item =
    mwRecentImportsByToken.get(token);

  const panel =
    document.querySelector(
      `.mw-recent-panel[data-token="${token}"]`
    );

  if (!item || !panel) {
    return;
  }

  if (!panel.hidden) {
    panel.hidden = true;
    return;
  }

  mwRecentCloseOtherPanels(token);

  panel.hidden = false;
  panel.innerHTML = `
    <div class="mw-go-status">
      Chargement de la configuration…
    </div>
  `;

  const [
    pipelinesResult,
    metadataResult,
  ] = await Promise.allSettled([
    request("/api/mobile/pipelines"),
    mwRecentResolveMetadata(item),
  ]);

  if (
    pipelinesResult.status !==
    "fulfilled"
  ) {
    panel.innerHTML = `
      <div class="mw-go-error">
        Impossible de charger les
        configurations de préparation.
      </div>
    `;
    return;
  }

  const pipelines = normalizeList(
    pipelinesResult.value,
    ["pipelines"]
  );

  if (!pipelines.length) {
    panel.innerHTML = `
      <div class="mw-go-error">
        Aucune configuration de préparation
        n’est disponible.
      </div>
    `;
    return;
  }

  const profileId =
    mwRecentProfileId(item);

  const metadata =
    metadataResult.status === "fulfilled"
      ? metadataResult.value
      : null;

  const instance =
    mwRecentFindInstance(
      metadata,
      profileId
    );

  const plates =
    mwGoPlateList(instance);

  const lastPipelineId = Number(
    localStorage.getItem(
      "wylyn3d.lastPipelineId"
    )
  );

  const rememberedPipelineExists =
    pipelines.some(
      (pipeline) =>
        Number(pipeline.id) ===
        lastPipelineId
    );

  const defaultPipelineId =
    rememberedPipelineExists
      ? lastPipelineId
      : (
          pipelines.length === 1
            ? Number(pipelines[0].id)
            : null
        );

  const plateStorageKey =
    (
      "wylyn3d.recentPlate." +
      (
        profileId ||
        mwRecentFileId(item)
      )
    );

  const rememberedPlate = Number(
    localStorage.getItem(
      plateStorageKey
    )
  );

  const plateValues =
    plates.length
      ? new Set([
          0,
          ...plates.map(
            (plate) => plate.index
          ),
        ])
      : new Set([
          0,
          ...Array.from(
            {length: 20},
            (_, index) => index + 1
          ),
        ]);

  const defaultPlate =
    plateValues.has(rememberedPlate)
      ? rememberedPlate
      : (
          plates[0]?.index || 1
        );

  panel.innerHTML = `
    <div>
      <label
        class="mw-label"
        for="mwRecentPipeline-${token}"
      >
        Configuration de préparation
      </label>

      <select
        id="mwRecentPipeline-${token}"
        class="mw-url-input"
      >
        <option
          value=""
          disabled
          ${
            defaultPipelineId
              ? ""
              : "selected"
          }
        >
          Choisis une configuration…
        </option>

        ${mwRecentPipelineOptions(
          pipelines
        )}
      </select>
    </div>

    <div>
      <label
        class="mw-label"
        for="mwRecentPlate-${token}"
      >
        Plateau à préparer
      </label>

      <select
        id="mwRecentPlate-${token}"
        class="mw-url-input"
      >
        ${
          plates.length
            ? mwRecentPlateOptions(plates)
            : mwRecentManualPlateOptions()
        }
      </select>

      ${
        plates.length
          ? ""
          : `
              <p class="mw-recent-help">
                Les métadonnées MakerWorld de ce
                fichier n’ont pas pu être relues.
                Vérifie le numéro du plateau.
              </p>
            `
      }
    </div>

    <button
      type="button"
      class="mw-primary-button"
      id="mwRecentStart-${token}"
      style="width: 100%;"
    >
      Préparer ce fichier
    </button>

    <div
      id="mwRecentResult-${token}"
      class="mw-recent-result"
    ></div>
  `;

  const pipelineSelect =
    document.getElementById(
      `mwRecentPipeline-${token}`
    );

  const plateSelect =
    document.getElementById(
      `mwRecentPlate-${token}`
    );

  if (defaultPipelineId) {
    pipelineSelect.value =
      String(defaultPipelineId);
  }

  plateSelect.value =
    String(defaultPlate);

  plateSelect.addEventListener(
    "change",
    () => {
      localStorage.setItem(
        plateStorageKey,
        plateSelect.value
      );
    }
  );

  document
    .getElementById(
      `mwRecentStart-${token}`
    )
    ?.addEventListener(
      "click",
      () =>
        mwRecentPrepare(
          token,
          item,
          pipelineSelect,
          plateSelect
        )
    );
}


async function mwRecentPrepare(
  token,
  item,
  pipelineSelect,
  plateSelect
) {
  const fileId =
    mwRecentFileId(item);

  const pipelineId = Number(
    pipelineSelect?.value
  );

  const selectedPlate = Number(
    plateSelect?.value
  );

  const button =
    document.getElementById(
      `mwRecentStart-${token}`
    );

  const resultContainer =
    document.getElementById(
      `mwRecentResult-${token}`
    );

  if (
    !Number.isInteger(fileId) ||
    fileId <= 0
  ) {
    showMessage(
      "Cet import récent ne contient pas d’identifiant Bambuddy valide.",
      "error"
    );
    return;
  }

  if (
    !Number.isInteger(pipelineId) ||
    pipelineId <= 0
  ) {
    showMessage(
      "Choisis une configuration de préparation.",
      "error"
    );
    return;
  }

  if (
    !Number.isInteger(selectedPlate) ||
    selectedPlate < 0
  ) {
    showMessage(
      "Choisis un plateau valide.",
      "error"
    );
    return;
  }

  localStorage.setItem(
    "wylyn3d.lastPipelineId",
    String(pipelineId)
  );

  button.disabled = true;
  pipelineSelect.disabled = true;
  plateSelect.disabled = true;
  button.textContent =
    "Préparation en cours…";

  resultContainer.innerHTML = `
    <div class="mw-go-status">
      1/2 — Vérification de l’imprimante,
      de l’AMS et des filaments…
    </div>
  `;

  const importResult = {
    filename:
      mwRecentFilename(item),
    library_file_id: fileId,
    was_existing: true,
  };

  try {
    const report = await request(
      (
        "/api/mobile/pipelines/" +
        `${pipelineId}/check-eligibility`
      ),
      {
        method: "POST",
        body: JSON.stringify({
          source_library_file_id:
            fileId,
        }),
      }
    );

    if (!report?.ok) {
      resultContainer.innerHTML =
        mwGoRenderReport(
          report,
          importResult
        );

      showMessage(
        "La préparation est bloquée.",
        "error"
      );
      return;
    }

    resultContainer.innerHTML = `
      <div class="mw-go-status">
        2/2 — Tranchage dans Bambuddy…
      </div>
    `;

    const prepareResult = await request(
      (
        "/api/mobile/pipelines/" +
        `${pipelineId}/prepare`
      ),
      {
        method: "POST",
        body: JSON.stringify({
          source_library_file_id:
            fileId,
          plate: selectedPlate,
        }),
      }
    );

    const jobId = Number(
      prepareResult?.job_id ||
      prepareResult?.slice_job_id ||
      prepareResult?.id
    );

    if (
      !Number.isInteger(jobId) ||
      jobId <= 0
    ) {
      throw new Error(
        "Bambuddy n’a pas renvoyé l’identifiant du tranchage."
      );
    }

    const jobOutcome =
      await mwGoPollSliceJob(
        jobId,
        resultContainer
      );

    resultContainer.innerHTML =
      mwGoRenderPrepared(
        report,
        importResult,
        prepareResult,
        jobOutcome
      );

    if (jobOutcome.success) {
      showMessage(
        "Fichier préparé dans Bambuddy. Aucune impression lancée.",
        "success"
      );
    }
    else if (jobOutcome.timed_out) {
      showMessage(
        "Le tranchage continue dans Bambuddy. Aucune impression lancée.",
        "success"
      );
    }
    else {
      showMessage(
        (
          jobOutcome?.job?.error_message ||
          jobOutcome?.job?.error ||
          "Le tranchage a échoué."
        ),
        "error"
      );
    }
  }
  catch (error) {
    const message =
      error?.message ||
      "La préparation a échoué.";

    resultContainer.innerHTML = `
      <div class="mw-go-error">
        <strong>Préparation interrompue</strong>
        <p>${mwEscapeHtml(message)}</p>
        <p>
          Aucune impression n’a été lancée.
        </p>
      </div>
    `;

    showMessage(
      message,
      "error"
    );
  }
  finally {
    button.disabled = false;
    pipelineSelect.disabled = false;
    plateSelect.disabled = false;
    button.textContent =
      "Préparer ce fichier";
  }
}


window.mwRenderRecentImports = function(data) {
  mwRecentInstallStyles();

  const element =
    $("makerworldRecentImports");

  if (!element) {
    return;
  }

  const imports = normalizeList(
    data,
    ["imports", "items", "results"]
  );

  mwRecentImportsByToken.clear();

  if (!imports.length) {
    element.innerHTML =
      '<p class="mw-muted">Aucun import récent.</p>';
    return;
  }

  element.innerHTML = imports
    .slice(0, 5)
    .map((item, index) => {
      const token =
        `recent-${index}-${Date.now()}`;

      mwRecentImportsByToken.set(
        token,
        item
      );

      const fileId =
        mwRecentFileId(item);

      return `
        <div
          class="mw-list-item mw-recent-card"
        >
          <strong>
            ${mwEscapeHtml(
              mwRecentFilename(item)
            )}
          </strong>

          <span>
            ${mwEscapeHtml(
              mwRecentDate(item)
            )}
          </span>

          ${
            fileId
              ? `
                  <div class="mw-recent-actions">
                    <button
                      type="button"
                      class="mw-recent-prepare-button"
                      data-mw-recent-token="${token}"
                    >
                      Préparer
                    </button>
                  </div>

                  <div
                    class="mw-recent-panel"
                    data-token="${token}"
                    hidden
                  ></div>
                `
              : `
                  <span class="mw-error-text">
                    Identifiant Bambuddy absent
                  </span>
                `
          }
        </div>
      `;
    })
    .join("");

  element
    .querySelectorAll(
      "[data-mw-recent-token]"
    )
    .forEach((button) => {
      button.addEventListener(
        "click",
        () =>
          mwRecentOpenPanel(
            button.dataset
              .mwRecentToken
          )
      );
    });
};

// ============================================================
// WYLYN3D_FILAMENT_MENU_V3
// Sélecteur de profils filament sans boucle MutationObserver.
// Préparation uniquement : aucune impression n'est lancée.
// ============================================================

(() => {
  if (window.__wylynFilamentMenuV3) {
    return;
  }

  window.__wylynFilamentMenuV3 = true;

  let filamentPresets = [];
  let pipelinesById = new Map();
  let activeContainer = null;
  let scanScheduled = false;


  function presetKey(preset) {
    return [
      preset?.source || "",
      preset?.id || "",
    ].join("::");
  }


  function presetRef(value) {
    const parts = String(value || "")
      .split("::");

    const source = parts.shift();
    const id = parts.join("::");

    if (
      ![
        "local",
        "orca_cloud",
        "cloud",
        "standard",
      ].includes(source) ||
      !id
    ) {
      return null;
    }

    return {
      source,
      id,
    };
  }


  function optionsHtml(selectedKey) {
    return filamentPresets
      .map((preset) => {
        const key = presetKey(preset);

        return `
          <option
            value="${mwEscapeHtml(key)}"
            ${
              key === selectedKey
                ? "selected"
                : ""
            }
          >
            ${mwEscapeHtml(preset.name)}
          </option>
        `;
      })
      .join("");
  }


  function pipelineById(value) {
    return (
      pipelinesById.get(Number(value)) ||
      null
    );
  }


  function storedSelection(
    prefix,
    slot,
    fallback
  ) {
    const saved = localStorage.getItem(
      `${prefix}.${slot}`
    );

    if (
      filamentPresets.some(
        (preset) =>
          presetKey(preset) === saved
      )
    ) {
      return saved;
    }

    if (
      filamentPresets.some(
        (preset) =>
          presetKey(preset) === fallback
      )
    ) {
      return fallback;
    }

    return presetKey(
      filamentPresets[0]
    );
  }


  function saveSelections(container) {
    if (!container) {
      return;
    }

    const prefix =
      container.dataset.storagePrefix;

    const selects = Array.from(
      container.querySelectorAll(
        "[data-wylyn-filament-select]"
      )
    );

    const applyAll =
      container.querySelector(
        "[data-wylyn-filament-apply-all]"
      );

    if (
      applyAll?.checked &&
      selects.length
    ) {
      const value = selects[0].value;

      for (
        const select
        of selects.slice(1)
      ) {
        select.value = value;
      }
    }

    for (const select of selects) {
      localStorage.setItem(
        (
          `${prefix}.` +
          `${select.dataset.slot}`
        ),
        select.value
      );
    }
  }


  function selectedPresets(container) {
    if (!container) {
      return [];
    }

    const selects = Array.from(
      container.querySelectorAll(
        "[data-wylyn-filament-select]"
      )
    );

    if (!selects.length) {
      return [];
    }

    const first = presetRef(
      selects[0].value
    );

    if (!first) {
      return [];
    }

    const applyAll =
      container.querySelector(
        "[data-wylyn-filament-apply-all]"
      );

    if (applyAll?.checked) {
      return selects.map(() => ({
        ...first,
      }));
    }

    const values = selects.map(
      (select) =>
        presetRef(select.value)
    );

    return values.every(Boolean)
      ? values
      : [];
  }


  function renderMenu(
    container,
    pipelineId,
    force = false
  ) {
    if (
      !container ||
      !filamentPresets.length
    ) {
      return;
    }

    const renderKey = String(
      pipelineId || ""
    );

    if (
      !force &&
      container.dataset.renderKey ===
        renderKey &&
      container.querySelector(
        "[data-wylyn-filament-select]"
      )
    ) {
      return;
    }

    const pipeline =
      pipelineById(pipelineId);

    const pipelinePresets =
      Array.isArray(
        pipeline?.filament_presets
      )
        ? pipeline.filament_presets
        : [];

    const slotCount = Math.max(
      pipelinePresets.length,
      1
    );

    const prefix =
      container.dataset.storagePrefix;

    const selectedKeys = Array.from(
      {
        length: slotCount,
      },
      (_, index) => {
        const fallback = presetKey(
          pipelinePresets[index]
        );

        return storedSelection(
          prefix,
          index + 1,
          fallback
        );
      }
    );

    const extraSelectors = Array.from(
      {
        length:
          Math.max(slotCount - 1, 0),
      },
      (_, offset) => {
        const slot = offset + 2;

        return `
          <div
            class="wylyn-filament-extra"
          >
            <label
              class="mw-label"
              for="${container.id}-slot-${slot}"
            >
              Profil filament n°${slot}
            </label>

            <select
              id="${container.id}-slot-${slot}"
              class="mw-url-input"
              data-wylyn-filament-select
              data-slot="${slot}"
            >
              ${optionsHtml(
                selectedKeys[slot - 1]
              )}
            </select>
          </div>
        `;
      }
    ).join("");

    container.innerHTML = `
      <label
        class="mw-label"
        for="${container.id}-slot-1"
      >
        Profil filament principal
      </label>

      <select
        id="${container.id}-slot-1"
        class="mw-url-input"
        data-wylyn-filament-select
        data-slot="1"
      >
        ${optionsHtml(
          selectedKeys[0]
        )}
      </select>

      ${
        slotCount > 1
          ? `
              <label
                class="wylyn-filament-apply"
              >
                <input
                  type="checkbox"
                  data-wylyn-filament-apply-all
                  checked
                >

                <span>
                  Utiliser ce profil pour les
                  ${slotCount} emplacements
                  filament
                </span>
              </label>

              <details
                class="wylyn-filament-advanced"
              >
                <summary>
                  Configuration multicolore
                </summary>

                <p class="mw-muted">
                  Décoche l’option précédente
                  pour choisir un profil
                  différent par couleur.
                </p>

                ${extraSelectors}
              </details>
            `
          : ""
      }
    `;

    container.dataset.renderKey =
      renderKey;

    const applyAll =
      container.querySelector(
        "[data-wylyn-filament-apply-all]"
      );

    const advanced =
      container.querySelector(
        ".wylyn-filament-advanced"
      );

    applyAll?.addEventListener(
      "change",
      () => {
        if (advanced) {
          advanced.open =
            !applyAll.checked;
        }

        saveSelections(container);
      }
    );

    container
      .querySelectorAll(
        "[data-wylyn-filament-select]"
      )
      .forEach((select) => {
        select.addEventListener(
          "change",
          () => saveSelections(
            container
          )
        );
      });

    saveSelections(container);
  }


  function ensureMainMenu() {
    const button =
      document.getElementById(
        "makerworldGoButton"
      );

    const pipelineSelect =
      document.getElementById(
        "makerworldPipelineSelect"
      );

    if (!button || !pipelineSelect) {
      return;
    }

    let container =
      document.getElementById(
        "makerworldFilamentFieldsV3"
      );

    if (!container) {
      container =
        document.createElement("div");

      container.id =
        "makerworldFilamentFieldsV3";

      container.className =
        "mw-go-field wylyn-filament-box";

      container.dataset.storagePrefix =
        "wylyn3d.filament.main";

      button.parentNode.insertBefore(
        container,
        button
      );
    }

    renderMenu(
      container,
      pipelineSelect.value
    );

    if (
      pipelineSelect.dataset
        .wylynFilamentV3Listener !== "1"
    ) {
      pipelineSelect.dataset
        .wylynFilamentV3Listener = "1";

      pipelineSelect.addEventListener(
        "change",
        () => renderMenu(
          container,
          pipelineSelect.value,
          true
        )
      );
    }
  }


  function ensureRecentMenus() {
    document
      .querySelectorAll(
        ".mw-recent-panel"
      )
      .forEach((panel) => {
        const button =
          panel.querySelector(
            '[id^="mwRecentStart-"]'
          );

        const pipelineSelect =
          panel.querySelector(
            '[id^="mwRecentPipeline-"]'
          );

        if (
          !button ||
          !pipelineSelect
        ) {
          return;
        }

        const token =
          panel.dataset.token ||
          button.id.replace(
            "mwRecentStart-",
            ""
          );

        let container =
          panel.querySelector(
            "[data-wylyn-filament-v3]"
          );

        if (!container) {
          container =
            document.createElement("div");

          container.id =
            `mwRecentFilamentV3-${token}`;

          container.className =
            "wylyn-filament-box";

          container.dataset
            .wylynFilamentV3 = "1";

          container.dataset
            .storagePrefix =
              (
                "wylyn3d.filament.recent." +
                token
              );

          button.parentNode.insertBefore(
            container,
            button
          );
        }

        renderMenu(
          container,
          pipelineSelect.value
        );

        if (
          pipelineSelect.dataset
            .wylynFilamentV3Listener !==
            "1"
        ) {
          pipelineSelect.dataset
            .wylynFilamentV3Listener =
              "1";

          pipelineSelect.addEventListener(
            "change",
            () => renderMenu(
              container,
              pipelineSelect.value,
              true
            )
          );
        }
      });
  }


  function scanInterface() {
    ensureMainMenu();
    ensureRecentMenus();
  }


  function scheduleScan() {
    if (scanScheduled) {
      return;
    }

    scanScheduled = true;

    window.requestAnimationFrame(() => {
      scanScheduled = false;
      scanInterface();
    });
  }


  function mutationIsRelevant(records) {
    for (const record of records) {
      for (const node of record.addedNodes) {
        if (
          !(node instanceof Element)
        ) {
          continue;
        }

        if (
          node.matches?.(
            "#makerworldGoButton," +
            ".mw-recent-panel," +
            '[id^="mwRecentStart-"]'
          ) ||
          node.querySelector?.(
            "#makerworldGoButton," +
            ".mw-recent-panel," +
            '[id^="mwRecentStart-"]'
          )
        ) {
          return true;
        }
      }
    }

    return false;
  }


  function installStyles() {
    if (
      document.getElementById(
        "wylynFilamentV3Styles"
      )
    ) {
      return;
    }

    const style =
      document.createElement("style");

    style.id =
      "wylynFilamentV3Styles";

    style.textContent = `
      .wylyn-filament-box {
        width: 100%;
        min-width: 0;
        box-sizing: border-box;
        margin-bottom: 22px;
      }

      .wylyn-filament-box select {
        width: 100%;
        max-width: 100%;
        box-sizing: border-box;
      }

      .wylyn-filament-apply {
        display: flex;
        align-items: flex-start;
        gap: 10px;
        margin-top: 14px;
        line-height: 1.35;
      }

      .wylyn-filament-apply input {
        width: auto;
        min-width: auto;
        margin-top: 4px;
      }

      .wylyn-filament-advanced {
        margin-top: 14px;
      }

      .wylyn-filament-extra {
        margin-top: 14px;
      }
    `;

    document.head.appendChild(style);
  }


  async function loadData() {
    const [
      presetData,
      pipelineData,
    ] = await Promise.all([
      request(
        "/api/mobile/filament-presets"
      ),
      request(
        "/api/mobile/pipelines"
      ),
    ]);

    filamentPresets =
      normalizeList(
        presetData,
        ["presets"]
      );

    const pipelines =
      normalizeList(
        pipelineData,
        ["pipelines"]
      );

    pipelinesById = new Map(
      pipelines.map(
        (pipeline) => [
          Number(pipeline.id),
          pipeline,
        ]
      )
    );

    if (!filamentPresets.length) {
      throw new Error(
        "Aucun profil filament personnalisé n’est disponible."
      );
    }
  }


  const originalRequest = request;

  request = async function(
    path,
    options = {}
  ) {
    const isPrepare =
      typeof path === "string" &&
      /^\/api\/mobile\/pipelines\/\d+\/prepare$/
        .test(path);

    if (!isPrepare) {
      return originalRequest(
        path,
        options
      );
    }

    const fallback =
      document.getElementById(
        "makerworldFilamentFieldsV3"
      );

    const container =
      activeContainer ||
      fallback;

    const presets =
      selectedPresets(container);

    if (!presets.length) {
      throw new Error(
        "Choisis un profil filament avant de préparer le fichier."
      );
    }

    let body = {};

    if (
      typeof options.body === "string"
    ) {
      body = JSON.parse(options.body);
    }
    else if (
      options.body &&
      typeof options.body === "object"
    ) {
      body = {
        ...options.body,
      };
    }

    body.filament_presets =
      presets;

    return originalRequest(
      path,
      {
        ...options,
        body: JSON.stringify(body),
      }
    );
  };


  document.addEventListener(
    "click",
    (event) => {
      const button =
        event.target?.closest?.(
          "button"
        );

      if (!button) {
        return;
      }

      if (
        button.id ===
        "makerworldGoButton"
      ) {
        activeContainer =
          document.getElementById(
            "makerworldFilamentFieldsV3"
          );

        return;
      }

      if (
        button.id?.startsWith(
          "mwRecentStart-"
        )
      ) {
        activeContainer =
          button
            .closest(".mw-recent-panel")
            ?.querySelector(
              "[data-wylyn-filament-v3]"
            ) ||
          null;
      }
    },
    true
  );


  async function initialise() {
    installStyles();

    try {
      await loadData();
    }
    catch (error) {
      // W3_P27F_EXPECTED_NO_PRESETS_NO_GLOBAL_ERROR_20261028
      // Installation vierge : pas de profil filament = etat attendu,
      // pas une erreur a afficher a chaque chargement Web.
      if (error?.message === "Aucun profil filament personnalisé n’est disponible.") {
        return;
      }
      console.error(
        "Profils filament indisponibles",
        error
      );

      showMessage(
        error?.message ||
        "Impossible de charger les profils filament.",
        "error"
      );

      return;
    }

    scanInterface();

    const observer =
      new MutationObserver(
        (records) => {
          if (
            mutationIsRelevant(records)
          ) {
            scheduleScan();
          }
        }
      );

    observer.observe(
      document.body,
      {
        childList: true,
        subtree: true,
      }
    );
  }


  if (
    document.readyState === "loading"
  ) {
    document.addEventListener(
      "DOMContentLoaded",
      initialise,
      {
        once: true,
      }
    );
  }
  else {
    initialise();
  }
})();

// ============================================================
// WYLYN3D_AMS_MAPPING_V4
// Associe chaque filament du projet à une bobine physique AMS.
// Cette version ne lance et ne met en file aucune impression.
// ============================================================

(() => {
  if (window.__wylynAmsMappingV4) {
    return;
  }

  window.__wylynAmsMappingV4 = true;

  let amsSlots = [];
  let filamentPresets = [];
  let presetByKey = new Map();
  let activeAmsContainer = null;
  let scanScheduled = false;


  function filamentKey(source, id) {
    return [
      source || "",
      id || "",
    ].join("::");
  }


  function selectedFilamentData(
    filamentContainer
  ) {
    if (!filamentContainer) {
      return [];
    }

    const selects = Array.from(
      filamentContainer.querySelectorAll(
        "[data-wylyn-filament-select]"
      )
    );

    const applyAll =
      filamentContainer.querySelector(
        "[data-wylyn-filament-apply-all]"
      );

    const values = selects.map(
      (select) => {
        const parts =
          String(select.value || "")
            .split("::");

        const source = parts.shift();
        const id = parts.join("::");

        return presetByKey.get(
          filamentKey(source, id)
        ) || {
          source,
          id,
          name:
            select.selectedOptions?.[0]
              ?.textContent?.trim() ||
            "Profil filament",
        };
      }
    );

    if (
      applyAll?.checked &&
      values.length
    ) {
      return values.map(() => ({
        ...values[0],
      }));
    }

    return values;
  }


  function materialFromName(name) {
    const normalized =
      String(name || "")
        .toUpperCase();

    for (const material of [
      "PETG",
      "TPU",
      "ASA",
      "ABS",
      "PLA",
      "PA",
      "PC",
    ]) {
      if (
        new RegExp(
          `(^|[^A-Z])${material}([^A-Z]|$)`
        ).test(normalized)
      ) {
        return material;
      }
    }

    return "";
  }


  function presetMaterial(preset) {
    return (
      String(
        preset?.filament_type || ""
      )
        .trim()
        .toUpperCase() ||
      materialFromName(
        preset?.name
      )
    );
  }


  function slotMaterial(slot) {
    return String(
      slot?.material || ""
    )
      .trim()
      .toUpperCase();
  }


  function translatedColor(name) {
    const translations = {
      Black: "Noir",
      Gray: "Gris",
      Grey: "Gris",
      White: "Blanc",
      Red: "Rouge",
      Blue: "Bleu",
      Green: "Vert",
      Yellow: "Jaune",
      Orange: "Orange",
      Turquoise: "Turquoise",
      "Sakura Pink": "Rose Sakura",
    };

    return (
      translations[name] ||
      name ||
      "Couleur inconnue"
    );
  }


  function remainingLabel(value) {
    const number = Number(value);

    if (!Number.isFinite(number)) {
      return "quantité inconnue";
    }

    return (
      `${Math.max(0, Math.round(number))} g`
    );
  }


  function slotLabel(slot) {
    const material = [
      slot?.brand,
      slot?.material,
      slot?.subtype,
    ]
      .filter(Boolean)
      .join(" ");

    return [
      (
        "AMS — emplacement n°" +
        slot.display_number
      ),
      translatedColor(
        slot.color_name
      ),
      material || "Filament inconnu",
      remainingLabel(
        slot.remaining_g
      ),
    ].join(" — ");
  }


  function slotOptions(
    selectedValue
  ) {
    return `
      <option value="">
        Choisis une bobine…
      </option>

      <option
        value="254"
        ${
          selectedValue === "254"
            ? "selected"
            : ""
        }
      >
        Porte-bobine extérieur
      </option>

      ${amsSlots
        .map((slot) => {
          const value = String(
            slot.global_tray_id
          );

          return `
            <option
              value="${value}"
              ${
                value === selectedValue
                  ? "selected"
                  : ""
              }
            >
              ${mwEscapeHtml(
                slotLabel(slot)
              )}
            </option>
          `;
        })
        .join("")}
    `;
  }


  function containerContext(
    filamentContainer
  ) {
    if (
      filamentContainer.id ===
      "makerworldFilamentFieldsV3"
    ) {
      return {
        type: "main",
        token: "main",
        button:
          document.getElementById(
            "makerworldGoButton"
          ),
        storagePrefix:
          "wylyn3d.ams.main",
      };
    }

    const panel =
      filamentContainer.closest(
        ".mw-recent-panel"
      );

    const token =
      panel?.dataset.token ||
      filamentContainer.id ||
      "recent";

    return {
      type: "recent",
      token,
      button:
        panel?.querySelector(
          '[id^="mwRecentStart-"]'
        ),
      storagePrefix:
        `wylyn3d.ams.recent.${token}`,
    };
  }


  function chosenMappings(
    amsContainer
  ) {
    if (!amsContainer) {
      return [];
    }

    const selects = Array.from(
      amsContainer.querySelectorAll(
        "[data-wylyn-ams-select]"
      )
    );

    return selects.map(
      (select) =>
        Number(select.value)
    );
  }


  function validateMapping(
    amsContainer,
    {
      showToast = false,
    } = {}
  ) {
    if (!amsContainer) {
      return {
        ok: false,
        message:
          "Choisis une bobine AMS.",
      };
    }

    const filamentContainer =
      amsContainer.previousElementSibling;

    const filamentData =
      selectedFilamentData(
        filamentContainer
      );

    const selects = Array.from(
      amsContainer.querySelectorAll(
        "[data-wylyn-ams-select]"
      )
    );

    const status =
      amsContainer.querySelector(
        "[data-wylyn-ams-status]"
      );

    if (
      !selects.length ||
      selects.some(
        (select) =>
          select.value === ""
      )
    ) {
      const result = {
        ok: false,
        message:
          "Choisis la bobine AMS à utiliser.",
      };

      if (status) {
        status.className =
          "wylyn-ams-status warning";

        status.textContent =
          result.message;
      }

      if (showToast) {
        showMessage(
          result.message,
          "error"
        );
      }

      return result;
    }

    for (
      let index = 0;
      index < selects.length;
      index += 1
    ) {
      const select = selects[index];

      const slot = amsSlots.find(
        (item) =>
          Number(
            item.global_tray_id
          ) === Number(select.value)
      );

      const preset =
        filamentData[index] ||
        filamentData[0];

      const expected =
        presetMaterial(preset);

      const actual =
        slotMaterial(slot);

      if (
        expected &&
        actual &&
        expected !== actual
      ) {
        const result = {
          ok: false,
          message:
            (
              `Incompatible : le profil ` +
              `${preset?.name || expected} ` +
              `est ${expected}, mais ` +
              `l’emplacement n°` +
              `${slot?.display_number} ` +
              `contient du ${actual}.`
            ),
        };

        if (status) {
          status.className =
            "wylyn-ams-status error";

          status.textContent =
            result.message;
        }

        if (showToast) {
          showMessage(
            result.message,
            "error"
          );
        }

        return result;
      }
    }

    const unknownMaterial =
      filamentData.some(
        (preset) =>
          !presetMaterial(preset)
      );

    if (status) {
      status.className =
        (
          "wylyn-ams-status " +
          (
            unknownMaterial
              ? "warning"
              : "success"
          )
        );

      status.textContent =
        unknownMaterial
          ? (
              "Bobine sélectionnée. " +
              "La matière du profil Cloud " +
              "n’a pas pu être vérifiée " +
              "automatiquement."
            )
          : (
              "Bobine compatible. " +
              "La quantité exacte nécessaire " +
              "sera contrôlée avant " +
              "l’impression."
            );
    }

    return {
      ok: true,
      message: "",
    };
  }


  function saveMapping(
    amsContainer
  ) {
    const prefix =
      amsContainer.dataset
        .storagePrefix;

    amsContainer
      .querySelectorAll(
        "[data-wylyn-ams-select]"
      )
      .forEach((select) => {
        localStorage.setItem(
          (
            `${prefix}.` +
            `${select.dataset.slot}`
          ),
          select.value
        );
      });

    validateMapping(amsContainer);
  }


  function renderAmsMenu(
    filamentContainer,
    {
      force = false,
    } = {}
  ) {
    if (
      !filamentContainer ||
      !amsSlots.length
    ) {
      return;
    }

    const context =
      containerContext(
        filamentContainer
      );

    if (!context.button) {
      return;
    }

    const filamentData =
      selectedFilamentData(
        filamentContainer
      );

    if (!filamentData.length) {
      return;
    }

    const signature = filamentData
      .map(
        (preset) =>
          filamentKey(
            preset.source,
            preset.id
          )
      )
      .join("|");

    let amsContainer =
      filamentContainer
        .nextElementSibling;

    if (
      !amsContainer?.matches?.(
        "[data-wylyn-ams-container]"
      )
    ) {
      amsContainer =
        document.createElement("div");

      amsContainer.dataset
        .wylynAmsContainer = "1";

      amsContainer.id =
        (
          "wylynAmsMapping-" +
          context.token
        );

      amsContainer.className =
        "wylyn-ams-box";

      amsContainer.dataset
        .storagePrefix =
          context.storagePrefix;

      filamentContainer
        .insertAdjacentElement(
          "afterend",
          amsContainer
        );
    }

    if (
      !force &&
      amsContainer.dataset.signature ===
        signature &&
      amsContainer.querySelector(
        "[data-wylyn-ams-select]"
      )
    ) {
      validateMapping(
        amsContainer
      );
      return;
    }

    const applyAll =
      filamentContainer.querySelector(
        "[data-wylyn-filament-apply-all]"
      );

    const mappingCount =
      applyAll?.checked
        ? 1
        : filamentData.length;

    const selectors = Array.from(
      {
        length: mappingCount,
      },
      (_, index) => {
        const slotNumber = index + 1;

        const saved =
          localStorage.getItem(
            (
              `${context.storagePrefix}.` +
              `${slotNumber}`
            )
          ) || "";

        const title =
          mappingCount === 1
            ? "Source du filament"
            : (
                "Source du filament n°" +
                slotNumber
              );

        return `
          <div
            class="wylyn-ams-field"
          >
            <label
              class="mw-label"
              for="${amsContainer.id}-slot-${slotNumber}"
            >
              ${title}
            </label>

            <select
              id="${amsContainer.id}-slot-${slotNumber}"
              class="mw-url-input"
              data-wylyn-ams-select
              data-slot="${slotNumber}"
            >
              ${slotOptions(saved)}
            </select>
          </div>
        `;
      }
    ).join("");

    amsContainer.innerHTML = `
      <div
        class="wylyn-ams-heading"
      >
        <strong>
          Source du filament (AMS ou externe)
        </strong>

        <button
          type="button"
          data-wylyn-ams-refresh
        >
          Actualiser
        </button>
      </div>

      ${selectors}

      ${
        applyAll?.checked &&
        filamentData.length > 1
          ? `
              <p class="mw-muted">
                Cette bobine sera associée aux
                ${filamentData.length}
                emplacements filament du projet.
              </p>
            `
          : ""
      }

      <p
        class="wylyn-ams-status warning"
        data-wylyn-ams-status
      >
        Choisis la bobine AMS à utiliser.
      </p>
    `;

    amsContainer.dataset.signature =
      signature;

    amsContainer
      .querySelectorAll(
        "[data-wylyn-ams-select]"
      )
      .forEach((select) => {
        select.addEventListener(
          "change",
          () => saveMapping(
            amsContainer
          )
        );
      });

    amsContainer
      .querySelector(
        "[data-wylyn-ams-refresh]"
      )
      ?.addEventListener(
        "click",
        async () => {
          await refreshAmsSlots();

          scanInterface(true);
        }
      );

    validateMapping(amsContainer);
  }


  function scanInterface(
    force = false
  ) {
    const main =
      document.getElementById(
        "makerworldFilamentFieldsV3"
      );

    renderAmsMenu(
      main,
      {
        force,
      }
    );

    document
      .querySelectorAll(
        "[data-wylyn-filament-v3]"
      )
      .forEach(
        (container) =>
          renderAmsMenu(
            container,
            {
              force,
            }
          )
      );
  }


  function scheduleScan(
    force = false
  ) {
    if (scanScheduled) {
      return;
    }

    scanScheduled = true;

    window.requestAnimationFrame(() => {
      scanScheduled = false;
      scanInterface(force);
    });
  }


  async function refreshAmsSlots() {
    const data = await request(
      "/api/mobile/printer/ams-slots"
    );

    // W3_P27G_NO_PHANTOM_AMS_20261028
    // Une installation vierge sans imprimante n'a pas d'AMS à charger.
    if (data?.configured === false && data?.reason === "printer_not_configured") {
      amsSlots = [];
      return;
    }

    amsSlots = normalizeList(
      data,
      ["slots"]
    );

    if (!amsSlots.length) {
      throw new Error(
        "Aucune bobine n’est détectée dans l’AMS."
      );
    }
  }


  async function loadData() {
    const [
      presetData,
    ] = await Promise.all([
      request(
        "/api/mobile/filament-presets"
      ),
      refreshAmsSlots(),
    ]);

    filamentPresets =
      normalizeList(
        presetData,
        ["presets"]
      );

    presetByKey = new Map(
      filamentPresets.map(
        (preset) => [
          filamentKey(
            preset.source,
            preset.id
          ),
          preset,
        ]
      )
    );
  }


  function mappingForContainer(
    amsContainer
  ) {
    const filamentContainer =
      amsContainer?.previousElementSibling;

    const filamentCount =
      selectedFilamentData(
        filamentContainer
      ).length;

    const values =
      chosenMappings(
        amsContainer
      );

    if (!values.length) {
      return [];
    }

    if (
      values.length === 1 &&
      filamentCount > 1
    ) {
      return Array.from(
        {
          length: filamentCount,
        },
        () => values[0]
      );
    }

    return values;
  }


  const previousRequest = request;

  request = async function(
    path,
    options = {}
  ) {
    const isPrepare =
      typeof path === "string" &&
      /^\/api\/mobile\/pipelines\/\d+\/prepare$/
        .test(path);

    if (!isPrepare) {
      return previousRequest(
        path,
        options
      );
    }

    const mainContainer =
      document.querySelector(
        (
          "#makerworldFilamentFieldsV3 " +
          "+ [data-wylyn-ams-container]"
        )
      );

    const amsContainer =
      activeAmsContainer ||
      mainContainer;

    const validation =
      validateMapping(
        amsContainer,
        {
          showToast: true,
        }
      );

    if (!validation.ok) {
      throw new Error(
        validation.message
      );
    }

    const mapping =
      mappingForContainer(
        amsContainer
      );

    let body = {};

    if (
      typeof options.body === "string"
    ) {
      body = JSON.parse(options.body);
    }
    else if (
      options.body &&
      typeof options.body === "object"
    ) {
      body = {
        ...options.body,
      };
    }

    body.ams_mapping =
      mapping;

    return previousRequest(
      path,
      {
        ...options,
        body: JSON.stringify(body),
      }
    );
  };


  document.addEventListener(
    "click",
    (event) => {
      const button =
        event.target?.closest?.(
          "button"
        );

      if (!button) {
        return;
      }

      let amsContainer = null;

      if (
        button.id ===
        "makerworldGoButton"
      ) {
        amsContainer =
          document.querySelector(
            (
              "#makerworldFilamentFieldsV3 " +
              "+ [data-wylyn-ams-container]"
            )
          );
      }
      else if (
        button.id?.startsWith(
          "mwRecentStart-"
        )
      ) {
        amsContainer =
          button
            .closest(".mw-recent-panel")
            ?.querySelector(
              "[data-wylyn-ams-container]"
            ) ||
          null;
      }
      else {
        return;
      }

      activeAmsContainer =
        amsContainer;

      const validation =
        validateMapping(
          amsContainer,
          {
            showToast: true,
          }
        );

      if (!validation.ok) {
        event.preventDefault();
        event.stopImmediatePropagation();
      }
    },
    true
  );


  document.addEventListener(
    "change",
    (event) => {
      const target = event.target;

      if (
        target?.matches?.(
          (
            "[data-wylyn-filament-select]," +
            "[data-wylyn-filament-apply-all]," +
            "#makerworldPipelineSelect," +
            '[id^="mwRecentPipeline-"]'
          )
        )
      ) {
        scheduleScan(true);
      }
    }
  );


  function installStyles() {
    if (
      document.getElementById(
        "wylynAmsMappingV4Styles"
      )
    ) {
      return;
    }

    const style =
      document.createElement("style");

    style.id =
      "wylynAmsMappingV4Styles";

    style.textContent = `
      .wylyn-ams-box {
        width: 100%;
        min-width: 0;
        box-sizing: border-box;
        margin-bottom: 22px;
        padding: 14px;
        border: 1px solid
          rgba(120, 145, 170, 0.35);
        border-radius: 14px;
      }

      .wylyn-ams-heading {
        display: flex;
        align-items: center;
        justify-content: space-between;
        gap: 12px;
        margin-bottom: 12px;
      }

      .wylyn-ams-heading button {
        min-height: 34px;
        padding: 6px 10px;
        border-radius: 10px;
        border: 1px solid
          rgba(120, 145, 170, 0.5);
        background: transparent;
        color: inherit;
      }

      .wylyn-ams-field +
      .wylyn-ams-field {
        margin-top: 14px;
      }

      .wylyn-ams-box select {
        width: 100%;
        max-width: 100%;
        box-sizing: border-box;
      }

      .wylyn-ams-status {
        margin: 12px 0 0;
        line-height: 1.4;
      }

      .wylyn-ams-status.success {
        color: #55d58a;
      }

      .wylyn-ams-status.warning {
        color: #e9bd5a;
      }

      .wylyn-ams-status.error {
        color: #ff7373;
      }
    `;

    document.head.appendChild(style);
  }


  async function initialise() {
    installStyles();

    try {
      await loadData();
    }
    catch (error) {
      console.error(
        "Chargement de l’AMS impossible",
        error
      );

      showMessage(
        error?.message ||
        "Impossible de charger l’AMS.",
        "error"
      );

      return;
    }

    scanInterface(true);

    const observer =
      new MutationObserver(
        (records) => {
          const relevant =
            records.some(
              (record) =>
                Array.from(
                  record.addedNodes
                ).some(
                  (node) =>
                    (
                      node instanceof Element
                      &&
                      (
                        node.matches?.(
                          (
                            "#makerworldFilamentFieldsV3," +
                            "[data-wylyn-filament-v3]," +
                            ".mw-recent-panel"
                          )
                        )
                        ||
                        node.querySelector?.(
                          (
                            "#makerworldFilamentFieldsV3," +
                            "[data-wylyn-filament-v3]," +
                            ".mw-recent-panel"
                          )
                        )
                      )
                    )
                )
            );

          if (relevant) {
            scheduleScan(true);
          }
        }
      );

    observer.observe(
      document.body,
      {
        childList: true,
        subtree: true,
      }
    );
  }


  if (
    document.readyState === "loading"
  ) {
    document.addEventListener(
      "DOMContentLoaded",
      initialise,
      {
        once: true,
      }
    );
  }
  else {
    initialise();
  }
})();

// ============================================================
// WYLYN3D_AMS_AUTOSELECT_V5
// Sélection automatique de la bobine AMS selon le profil choisi.
// Ne crée aucun inventaire et ne lance aucune impression.
// ============================================================

(() => {
  if (window.__wylynAmsAutoselectV5) {
    return;
  }

  window.__wylynAmsAutoselectV5 = true;

  const MEMORY_KEY =
    "wylyn3d.amsProfileAssociationsV5";

  const programmaticChanges =
    new WeakSet();

  let presets = [];
  let slots = [];
  let presetIndex = new Map();
  let scheduled = false;


  function normalizeText(value) {
    return String(value || "")
      .normalize("NFD")
      .replace(
        /[\u0300-\u036f]/g,
        ""
      )
      .toUpperCase()
      .replace(
        /[^A-Z0-9]+/g,
        " "
      )
      .trim();
  }


  function normalizedHex(value) {
    const raw = String(value || "")
      .replace("#", "")
      .trim()
      .toUpperCase();

    if (raw.length === 8) {
      return raw.slice(0, 6);
    }

    if (raw.length === 6) {
      return raw;
    }

    return "";
  }


  function presetKey(source, id) {
    return [
      source || "",
      id || "",
    ].join("::");
  }


  function selectedPreset(
    select
  ) {
    const parts =
      String(select?.value || "")
        .split("::");

    const source = parts.shift();
    const id = parts.join("::");

    const found = presetIndex.get(
      presetKey(source, id)
    );

    if (found) {
      return found;
    }

    return {
      source,
      id,
      name:
        select?.selectedOptions?.[0]
          ?.textContent?.trim() ||
        "Profil filament",
      filament_type: null,
      filament_colour: null,
    };
  }


  function materialFrom(value) {
    const text = normalizeText(value);

    for (const material of [
      "PETG",
      "PLA",
      "TPU",
      "ASA",
      "ABS",
      "PA",
      "PC",
    ]) {
      if (
        new RegExp(
          `(^| )${material}( |$)`
        ).test(text)
      ) {
        return material;
      }
    }

    return "";
  }


  function subtypeTokens(value) {
    const text = normalizeText(value);

    const known = [
      "BASIC",
      "MATTE",
      "SILK",
      "METAL",
      "MARBLE",
      "CF",
      "HF",
      "LITE",
      "PLUS",
      "RAPID",
      "TOUGH",
    ];

    return known.filter(
      (token) =>
        new RegExp(
          `(^| )${token}( |$)`
        ).test(text)
    );
  }


  function brandFrom(value) {
    const text = normalizeText(value);

    if (
      text.includes("BAMBU LAB") ||
      new RegExp(
        "(^| )BBL( |$)"
      ).test(text)
    ) {
      return "BAMBU LAB";
    }

    if (
      text.includes("ANYCUBIC") ||
      text.includes("ANYC")
    ) {
      return "ANYCUBIC";
    }

    if (text.includes("ESUN")) {
      return "ESUN";
    }

    if (text.includes("SUNLU")) {
      return "SUNLU";
    }

    if (text.includes("POLYMAKER")) {
      return "POLYMAKER";
    }

    return "";
  }


  const colorAliases = {
    NOIR: [
      "NOIR",
      "BLACK",
    ],
    BLANC: [
      "BLANC",
      "WHITE",
    ],
    GRIS: [
      "GRIS",
      "GREY",
      "GRAY",
    ],
    ROUGE: [
      "ROUGE",
      "RED",
    ],
    BLEU: [
      "BLEU",
      "BLUE",
    ],
    VERT: [
      "VERT",
      "GREEN",
    ],
    JAUNE: [
      "JAUNE",
      "YELLOW",
    ],
    ORANGE: [
      "ORANGE",
    ],
    ROSE: [
      "ROSE",
      "PINK",
      "SAKURA",
    ],
    VIOLET: [
      "VIOLET",
      "PURPLE",
    ],
    TURQUOISE: [
      "TURQUOISE",
      "CYAN",
    ],
    MARRON: [
      "MARRON",
      "BROWN",
    ],
    BEIGE: [
      "BEIGE",
    ],
    ARGENT: [
      "ARGENT",
      "SILVER",
    ],
    OR: [
      "GOLD",
      "DORE",
    ],
  };


  function colorFrom(value) {
    const text = normalizeText(value);

    for (
      const [
        canonical,
        aliases,
      ]
      of Object.entries(
        colorAliases
      )
    ) {
      if (
        aliases.some(
          (alias) =>
            new RegExp(
              `(^| )${alias}( |$)`
            ).test(text)
        )
      ) {
        return canonical;
      }
    }

    return "";
  }


  function readMemory() {
    try {
      const raw =
        localStorage.getItem(
          MEMORY_KEY
        );

      const parsed = raw
        ? JSON.parse(raw)
        : {};

      return (
        parsed &&
        typeof parsed === "object"
      )
        ? parsed
        : {};
    }
    catch {
      return {};
    }
  }


  function writeMemory(value) {
    try {
      localStorage.setItem(
        MEMORY_KEY,
        JSON.stringify(value)
      );
    }
    catch {
      // Une détection automatique reste possible.
    }
  }


  function profileIdentity(preset) {
    return presetKey(
      preset?.source,
      preset?.id
    );
  }


  function slotByTrayId(value) {
    const trayId = Number(value);

    return slots.find(
      (slot) =>
        Number(
          slot.global_tray_id
        ) === trayId
    ) || null;
  }


  function scoreSlot(
    preset,
    slot
  ) {
    const profileName =
      preset?.name || "";

    const profileMaterial =
      normalizeText(
        preset?.filament_type
      ) ||
      materialFrom(
        profileName
      );

    const physicalMaterial =
      normalizeText(
        slot?.material
      );

    if (
      profileMaterial &&
      physicalMaterial &&
      profileMaterial !==
        physicalMaterial
    ) {
      return {
        compatible: false,
        score: -1000,
        reasons: [],
      };
    }

    let score = 0;
    const reasons = [];

    if (
      profileMaterial &&
      physicalMaterial &&
      profileMaterial ===
        physicalMaterial
    ) {
      score += 40;
      reasons.push("matière");
    }

    const profileHex =
      normalizedHex(
        preset?.filament_colour
      );

    const slotHex =
      normalizedHex(
        slot?.rgba
      );

    if (
      profileHex &&
      slotHex &&
      profileHex === slotHex
    ) {
      score += 70;
      reasons.push("couleur exacte");
    }
    else {
      const profileColor =
        colorFrom(profileName);

      const slotColor =
        colorFrom(
          slot?.color_name
        );

      if (
        profileColor &&
        slotColor &&
        profileColor === slotColor
      ) {
        score += 55;
        reasons.push("couleur");
      }
    }

    const profileBrand =
      brandFrom(profileName);

    const physicalBrand =
      brandFrom(slot?.brand);

    if (
      profileBrand &&
      physicalBrand &&
      profileBrand === physicalBrand
    ) {
      score += 20;
      reasons.push("marque");
    }

    const profileSubtypes =
      subtypeTokens(profileName);

    const slotSubtypes =
      subtypeTokens(
        [
          slot?.subtype,
          slot?.preset_name,
        ].filter(Boolean).join(" ")
      );

    const matchingSubtypes =
      profileSubtypes.filter(
        (token) =>
          slotSubtypes.includes(token)
      );

    if (matchingSubtypes.length) {
      score += 15;
      reasons.push("variante");
    }

    return {
      compatible: true,
      score,
      reasons,
    };
  }


  function bestSlotFor(preset) {
    const identity =
      profileIdentity(preset);

    const memory = readMemory();

    const rememberedTray =
      Number(memory[identity]);

    if (
      Number.isInteger(
        rememberedTray
      )
    ) {
      const rememberedSlot =
        slotByTrayId(
          rememberedTray
        );

      if (rememberedSlot) {
        const match = scoreSlot(
          preset,
          rememberedSlot
        );

        if (match.compatible) {
          return {
            slot: rememberedSlot,
            confident: true,
            reason:
              "association mémorisée",
          };
        }
      }
    }

    const ranked = slots
      .map((slot) => ({
        slot,
        ...scoreSlot(
          preset,
          slot
        ),
      }))
      .filter(
        (item) =>
          item.compatible
      )
      .sort(
        (left, right) =>
          right.score - left.score
      );

    const first = ranked[0];
    const second = ranked[1];

    if (!first) {
      return {
        slot: null,
        confident: false,
        reason:
          "aucune bobine compatible",
      };
    }

    const uniqueEnough =
      (
        first.score >= 80 &&
        (
          !second ||
          first.score -
            second.score >= 15
        )
      );

    return {
      slot: first.slot,
      confident:
        uniqueEnough,
      reason:
        first.reasons.join(", "),
      score:
        first.score,
    };
  }


  function compactLabel(slot) {
    const remaining =
      Number(slot?.remaining_g);

    const remainingText =
      Number.isFinite(remaining)
        ? (
            Math.max(
              0,
              Math.round(remaining)
            ) +
            " g"
          )
        : "quantité inconnue";

    return [
      (
        "AMS n°" +
        slot.display_number
      ),
      slot.color_name ||
        "couleur inconnue",
      remainingText,
    ].join(" — ");
  }


  function physicalSelects(
    amsContainer
  ) {
    return Array.from(
      amsContainer.querySelectorAll(
        "[data-wylyn-ams-select]"
      )
    );
  }


  function selectedProfiles(
    amsContainer
  ) {
    const filamentContainer =
      amsContainer.previousElementSibling;

    if (!filamentContainer) {
      return [];
    }

    const selects = Array.from(
      filamentContainer.querySelectorAll(
        "[data-wylyn-filament-select]"
      )
    );

    const applyAll =
      filamentContainer.querySelector(
        "[data-wylyn-filament-apply-all]"
      );

    const profileValues =
      selects.map(
        selectedPreset
      );

    if (
      applyAll?.checked &&
      profileValues.length
    ) {
      return [
        profileValues[0],
      ];
    }

    return profileValues;
  }


  function saveManualAssociation(
    preset,
    trayId
  ) {
    const identity =
      profileIdentity(preset);

    if (!identity || !trayId) {
      return;
    }

    const memory = readMemory();

    memory[identity] =
      Number(trayId);

    writeMemory(memory);
  }


  function removeCompactBox(
    amsContainer
  ) {
    amsContainer
      .querySelectorAll(
        "[data-wylyn-ams-compact]"
      )
      .forEach(
        (element) =>
          element.remove()
      );
  }


  function showManualFields(
    amsContainer
  ) {
    amsContainer.classList.add(
      "wylyn-ams-manual-open"
    );

    physicalSelects(
      amsContainer
    ).forEach((select) => {
      select
        .closest(".wylyn-ams-field")
        ?.classList.remove(
          "wylyn-ams-field-hidden"
        );
    });

    amsContainer
      .querySelector(
        "[data-wylyn-ams-compact]"
      )
      ?.classList.add(
        "wylyn-ams-compact-hidden"
      );
  }


  function renderCompact(
    amsContainer,
    matches
  ) {
    removeCompactBox(
      amsContainer
    );

    if (
      !matches.length ||
      !matches.every(
        (match) =>
          match.confident &&
          match.slot
      )
    ) {
      return;
    }

    const box =
      document.createElement("div");

    box.dataset.wylynAmsCompact =
      "1";

    box.className =
      "wylyn-ams-compact";

    const rows = matches
      .map(
        (match, index) => `
          <div
            class="wylyn-ams-compact-row"
          >
            <span
              class="wylyn-ams-check"
            >
              ✓
            </span>

            <span>
              ${
                matches.length > 1
                  ? (
                      "Filament n°" +
                      (index + 1) +
                      " — "
                    )
                  : ""
              }
              ${mwEscapeHtml(
                compactLabel(
                  match.slot
                )
              )}
            </span>
          </div>
        `
      )
      .join("");

    box.innerHTML = `
      <div>
        <strong>
          Bobine détectée automatiquement
        </strong>

        ${rows}

        <p class="mw-muted">
          Correspondance :
          ${mwEscapeHtml(
            [
              ...new Set(
                matches.map(
                  (match) =>
                    match.reason
                )
              ),
            ].join(" / ")
          )}
        </p>
      </div>

      <button
        type="button"
        data-wylyn-ams-change
      >
        Changer
      </button>
    `;

    const heading =
      amsContainer.querySelector(
        ".wylyn-ams-heading"
      );

    if (heading) {
      heading.insertAdjacentElement(
        "afterend",
        box
      );
    }
    else {
      amsContainer.prepend(box);
    }

    physicalSelects(
      amsContainer
    ).forEach((select) => {
      select
        .closest(".wylyn-ams-field")
        ?.classList.add(
          "wylyn-ams-field-hidden"
        );
    });

    box
      .querySelector(
        "[data-wylyn-ams-change]"
      )
      ?.addEventListener(
        "click",
        () => showManualFields(
          amsContainer
        )
      );
  }


  function processContainer(
    amsContainer
  ) {
    if (!amsContainer) {
      return;
    }

    const selects =
      physicalSelects(
        amsContainer
      );

    const selected =
      selectedProfiles(
        amsContainer
      );

    if (
      !selects.length ||
      !selected.length
    ) {
      return;
    }

    const matches = [];

    for (
      let index = 0;
      index < selects.length;
      index += 1
    ) {
      const select =
        selects[index];

      const preset =
        selected[index] ||
        selected[0];

      const match =
        bestSlotFor(preset);

      matches.push(match);

      if (
        match.confident &&
        match.slot
      ) {
        const desiredValue =
          String(
            match.slot
              .global_tray_id
          );

        if (
          select.value !==
          desiredValue
        ) {
          programmaticChanges.add(
            select
          );

          select.value =
            desiredValue;

          select.dispatchEvent(
            new Event(
              "change",
              {
                bubbles: true,
              }
            )
          );
        }
      }
    }

    if (
      !amsContainer.classList.contains(
        "wylyn-ams-manual-open"
      )
    ) {
      renderCompact(
        amsContainer,
        matches
      );
    }
  }


  function processAll() {
    document
      .querySelectorAll(
        "[data-wylyn-ams-container]"
      )
      .forEach(
        processContainer
      );
  }


  function scheduleProcess() {
    if (scheduled) {
      return;
    }

    scheduled = true;

    window.requestAnimationFrame(() => {
      scheduled = false;
      processAll();
    });
  }


  async function loadData() {
    const [
      presetResponse,
      slotResponse,
    ] = await Promise.all([
      fetch(
        "/api/mobile/filament-presets"
      ).then(
        (response) =>
          response.json()
      ),
      fetch(
        "/api/mobile/printer/ams-slots"
      ).then(
        (response) =>
          response.json()
      ),
    ]);

    presets =
      Array.isArray(
        presetResponse?.presets
      )
        ? presetResponse.presets
        : [];

    slots =
      Array.isArray(
        slotResponse?.slots
      )
        ? slotResponse.slots
        : [];

    presetIndex = new Map(
      presets.map(
        (preset) => [
          presetKey(
            preset.source,
            preset.id
          ),
          preset,
        ]
      )
    );
  }


  document.addEventListener(
    "change",
    (event) => {
      const target =
        event.target;

      if (
        target?.matches?.(
          "[data-wylyn-ams-select]"
        )
      ) {
        if (
          programmaticChanges.has(
            target
          )
        ) {
          programmaticChanges.delete(
            target
          );
        }
        else {
          const amsContainer =
            target.closest(
              "[data-wylyn-ams-container]"
            );

          const profiles =
            selectedProfiles(
              amsContainer
            );

          const selects =
            physicalSelects(
              amsContainer
            );

          const index =
            selects.indexOf(target);

          const preset =
            profiles[index] ||
            profiles[0];

          if (
            preset &&
            target.value !== ""
          ) {
            saveManualAssociation(
              preset,
              target.value
            );
          }
        }
      }

      if (
        target?.matches?.(
          (
            "[data-wylyn-filament-select]," +
            "[data-wylyn-filament-apply-all]"
          )
        )
      ) {
        const amsContainer =
          target
            .closest(
              ".wylyn-filament-box"
            )
            ?.nextElementSibling;

        if (
          amsContainer?.matches?.(
            "[data-wylyn-ams-container]"
          )
        ) {
          amsContainer.classList.remove(
            "wylyn-ams-manual-open"
          );
        }
      }

      scheduleProcess();
    }
  );


  const observer =
    new MutationObserver(
      (records) => {
        const relevant =
          records.some(
            (record) =>
              Array.from(
                record.addedNodes
              ).some(
                (node) =>
                  (
                    node instanceof Element
                    &&
                    (
                      node.matches?.(
                        "[data-wylyn-ams-container]"
                      )
                      ||
                      node.querySelector?.(
                        "[data-wylyn-ams-container]"
                      )
                    )
                  )
              )
          );

        if (relevant) {
          scheduleProcess();
        }
      }
    );


  async function initialise() {
    try {
      await loadData();
    }
    catch (error) {
      console.error(
        "Auto-sélection AMS indisponible",
        error
      );

      return;
    }

    observer.observe(
      document.body,
      {
        childList: true,
        subtree: true,
      }
    );

    processAll();
  }


  if (
    document.readyState === "loading"
  ) {
    document.addEventListener(
      "DOMContentLoaded",
      initialise,
      {
        once: true,
      }
    );
  }
  else {
    initialise();
  }


  if (
    !document.getElementById(
      "wylynAmsAutoselectV5Styles"
    )
  ) {
    const style =
      document.createElement("style");

    style.id =
      "wylynAmsAutoselectV5Styles";

    style.textContent = `
      .wylyn-ams-compact {
        display: flex;
        align-items: flex-start;
        justify-content: space-between;
        gap: 12px;
        margin-bottom: 12px;
        padding: 12px;
        border: 1px solid
          rgba(85, 213, 138, 0.55);
        border-radius: 12px;
      }

      .wylyn-ams-compact-hidden {
        display: none;
      }

      .wylyn-ams-compact-row {
        display: flex;
        align-items: flex-start;
        gap: 8px;
        margin-top: 7px;
        line-height: 1.35;
      }

      .wylyn-ams-check {
        color: #55d58a;
        font-weight: 700;
      }

      .wylyn-ams-compact button {
        flex: 0 0 auto;
        min-height: 34px;
        padding: 6px 10px;
        border-radius: 10px;
        border: 1px solid
          rgba(120, 145, 170, 0.5);
        background: transparent;
        color: inherit;
      }

      .wylyn-ams-field-hidden {
        display: none;
      }

      .wylyn-ams-manual-open
      .wylyn-ams-field-hidden {
        display: block;
      }
    `;

    document.head.appendChild(style);
  }
})();

// ============================================================
// WYLYN3D_QUEUE_ACTION_V5
// Mise en file et démarrage volontaire avec confirmation.
// Le contrôle de filament Bambuddy n'est jamais contourné.
// ============================================================

(() => {
  if (window.__wylynQueueActionV5) {
    return;
  }

  window.__wylynQueueActionV5 = true;

  const STORAGE_KEY =
    "wylyn3d.queueContextV5";

  let activeTarget = {
    type: "main",
    token: "main",
  };

  let context = loadContext();


  function loadContext() {
    try {
      const raw =
        localStorage.getItem(
          STORAGE_KEY
        );

      return raw
        ? JSON.parse(raw)
        : null;
    }
    catch {
      return null;
    }
  }


  function saveContext(value) {
    context = value;

    try {
      if (value) {
        localStorage.setItem(
          STORAGE_KEY,
          JSON.stringify(value)
        );
      }
      else {
        localStorage.removeItem(
          STORAGE_KEY
        );
      }
    }
    catch {
      // Le parcours courant reste utilisable.
    }

    renderPanel();
  }


  function parseJson(value) {
    if (
      typeof value !== "string"
    ) {
      return value;
    }

    try {
      return JSON.parse(value);
    }
    catch {
      return value;
    }
  }


  function recursiveValue(
    root,
    preferredKeys,
    predicate
  ) {
    const seen = new Set();

    function visit(raw) {
      const value = parseJson(raw);

      if (
        value === null ||
        value === undefined ||
        typeof value !== "object"
      ) {
        return null;
      }

      if (seen.has(value)) {
        return null;
      }

      seen.add(value);

      if (!Array.isArray(value)) {
        for (
          const key
          of preferredKeys
        ) {
          const candidate =
            value[key];

          if (predicate(candidate)) {
            return candidate;
          }
        }
      }

      const children =
        Array.isArray(value)
          ? value
          : Object.values(value);

      for (const child of children) {
        const result = visit(child);

        if (result !== null) {
          return result;
        }
      }

      return null;
    }

    return visit(root);
  }


  function positiveInteger(
    root,
    keys
  ) {
    const value = recursiveValue(
      root,
      keys,
      (candidate) => {
        const number =
          Number(candidate);

        return (
          Number.isInteger(number) &&
          number > 0
        );
      }
    );

    const number = Number(value);

    return (
      Number.isInteger(number) &&
      number > 0
    )
      ? number
      : null;
  }


  function integerArray(
    root,
    keys
  ) {
    const value = recursiveValue(
      root,
      keys,
      (candidate) =>
        Array.isArray(candidate)
    );

    if (!Array.isArray(value)) {
      return [];
    }

    return value
      .map(Number)
      .filter(
        (number) =>
          Number.isInteger(number) &&
          number >= 0
      );
  }


  function stringValue(
    root,
    keys
  ) {
    const value = recursiveValue(
      root,
      keys,
      (candidate) =>
        (
          typeof candidate ===
            "string"
          &&
          candidate.trim() !== ""
        )
    );

    return (
      typeof value === "string"
    )
      ? value
      : "";
  }


  function visibleElement(
    selector
  ) {
    const elements = Array.from(
      document.querySelectorAll(
        selector
      )
    );

    return (
      elements.find(
        (element) =>
          element.offsetParent !== null
      )
      ||
      elements[0]
      ||
      null
    );
  }


  function currentProfileNames() {
    const filamentContainer =
      visibleElement(
        ".wylyn-filament-box"
      );

    if (!filamentContainer) {
      return [];
    }

    const selects = Array.from(
      filamentContainer.querySelectorAll(
        "[data-wylyn-filament-select]"
      )
    );

    const applyAll =
      filamentContainer.querySelector(
        "[data-wylyn-filament-apply-all]"
      );

    const names = selects
      .map(
        (select) =>
          select.selectedOptions?.[0]
            ?.textContent?.trim() ||
          ""
      )
      .filter(Boolean);

    if (
      applyAll?.checked &&
      names.length
    ) {
      return [names[0]];
    }

    return [
      ...new Set(names),
    ];
  }


  function currentAmsSummary() {
    const container =
      visibleElement(
        "[data-wylyn-ams-container]"
      );

    if (!container) {
      return [];
    }

    const compactRows = Array.from(
      container.querySelectorAll(
        ".wylyn-ams-compact-row"
      )
    )
      .map(
        (row) =>
          String(
            row.textContent || ""
          )
            .replace("✓", "")
            .replace(/\s+/g, " ")
            .trim()
      )
      .filter(Boolean);

    if (compactRows.length) {
      return compactRows;
    }

    return Array.from(
      container.querySelectorAll(
        "[data-wylyn-ams-select]"
      )
    )
      .map(
        (select) =>
          select.selectedOptions?.[0]
            ?.textContent?.trim() ||
          ""
      )
      .filter(Boolean);
  }


  function currentAmsMapping() {
    const container =
      visibleElement(
        "[data-wylyn-ams-container]"
      );

    if (!container) {
      return [];
    }

    const values = Array.from(
      container.querySelectorAll(
        "[data-wylyn-ams-select]"
      )
    )
      .map(
        (select) =>
          Number(select.value)
      )
      .filter(
        (number) =>
          Number.isInteger(number) &&
          number >= 0
      );

    if (!values.length) {
      return [];
    }

    const filamentContainer =
      container.previousElementSibling;

    const filamentCount =
      filamentContainer
        ?.querySelectorAll(
          "[data-wylyn-filament-select]"
        )
        .length || 1;

    if (
      values.length === 1 &&
      filamentCount > 1
    ) {
      return Array.from(
        {
          length: filamentCount,
        },
        () => values[0]
      );
    }

    return values;
  }


  function requestBody(init) {
    const body =
      init?.body;

    if (
      typeof body === "string"
    ) {
      return parseJson(body);
    }

    return (
      body &&
      typeof body === "object"
    )
      ? body
      : {};
  }


  function targetFromClick(button) {
    if (
      button?.id ===
      "makerworldGoButton"
    ) {
      return {
        type: "main",
        token: "main",
      };
    }

    if (
      button?.id?.startsWith(
        "mwRecentStart-"
      )
    ) {
      return {
        type: "recent",
        token:
          button.id.replace(
            "mwRecentStart-",
            ""
          ),
      };
    }

    return null;
  }


  function targetContainer() {
    if (
      context?.target?.type ===
      "recent"
    ) {
      const button =
        document.getElementById(
          (
            "mwRecentStart-" +
            context.target.token
          )
        );

      return (
        button?.closest(
          ".mw-recent-panel"
        )
        ||
        button?.parentElement
        ||
        null
      );
    }

    const button =
      document.getElementById(
        "makerworldGoButton"
      );

    return (
      button?.parentElement
      ||
      document.getElementById(
        "makerworldGoResult"
      )
      ||
      null
    );
  }


  function insertAfterPrepareButton(
    panel,
    container
  ) {
    let button = null;

    if (
      context?.target?.type ===
      "recent"
    ) {
      button = document.getElementById(
        (
          "mwRecentStart-" +
          context.target.token
        )
      );
    }
    else {
      button = document.getElementById(
        "makerworldGoButton"
      );
    }

    if (
      button &&
      button.parentElement ===
        container
    ) {
      button.insertAdjacentElement(
        "afterend",
        panel
      );
      return;
    }

    container.prepend(panel);
  }


  function statusIsComplete(value) {
    const normalized =
      String(value || "")
        .trim()
        .toLowerCase();

    return [
      "completed",
      "complete",
      "finished",
      "success",
      "succeeded",
      "done",
      "terminé",
      "termine",
    ].includes(normalized);
  }


  function plateLabel() {
    const plate = Number(
      context?.plate_id
    );

    if (plate === 0) {
      return "Tous les plateaux";
    }

    if (
      Number.isInteger(plate) &&
      plate > 0
    ) {
      return (
        "Plateau n°" +
        plate
      );
    }

    return "Plateau non précisé";
  }


  async function printerName() {
    if (context?.printer_name) {
      return context.printer_name;
    }

    try {
      const response = await fetch(
        "/api/mobile/printer/ams-slots"
      );

      const data =
        await response.json();

      const name =
        data?.printer?.name ||
        (
          "Imprimante n°" +
          (
            context?.printer_id ||
            window.w3BridgePrinterId?.() || 0
          )
        );

      context = {
        ...(context || {}),
        printer_name: name,
      };

      return name;
    }
    catch {
      return (
        "Imprimante n°" +
        (
          context?.printer_id ||
          1
        )
      );
    }
  }


  function ensureModal() {
    let overlay =
      document.getElementById(
        "wylynPrintConfirmOverlay"
      );

    if (overlay) {
      return overlay;
    }

    overlay =
      document.createElement("div");

    overlay.id =
      "wylynPrintConfirmOverlay";

    overlay.className =
      "wylyn-print-confirm-overlay";

    overlay.hidden = true;

    overlay.innerHTML = `
      <div
        class="wylyn-print-confirm-modal"
        role="dialog"
        aria-modal="true"
        aria-labelledby="wylynPrintConfirmTitle"
      >
        <h2
          id="wylynPrintConfirmTitle"
        >
          Confirmer l’impression
        </h2>

        <div
          class="wylyn-print-summary"
          data-wylyn-print-summary
        ></div>

        <p
          class="wylyn-print-warning"
        >
          Bambuddy vérifiera la quantité
          réellement disponible avant le
          démarrage. Cette vérification ne
          sera pas contournée.
        </p>

        <p
          class="wylyn-print-modal-status"
          data-wylyn-print-modal-status
        ></p>

        <div
          class="wylyn-print-confirm-actions"
        >
          <button
            type="button"
            data-wylyn-print-cancel
          >
            Annuler
          </button>

          <button
            type="button"
            class="mw-primary-button"
            data-wylyn-print-confirm
          >
            Confirmer et lancer
          </button>
        </div>
      </div>
    `;

    document.body.appendChild(
      overlay
    );

    overlay
      .querySelector(
        "[data-wylyn-print-cancel]"
      )
      ?.addEventListener(
        "click",
        closeModal
      );

    overlay.addEventListener(
      "click",
      (event) => {
        if (event.target === overlay) {
          closeModal();
        }
      }
    );

    document.addEventListener(
      "keydown",
      (event) => {
        if (
          event.key === "Escape" &&
          !overlay.hidden
        ) {
          closeModal();
        }
      }
    );

    return overlay;
  }


  function closeModal() {
    const overlay =
      document.getElementById(
        "wylynPrintConfirmOverlay"
      );

    if (!overlay) {
      return;
    }

    overlay.hidden = true;

    document.body.classList.remove(
      "wylyn-print-modal-open"
    );
  }


  async function openModal() {
    // WYLYN3D_PRINT_PREFLIGHT_MODAL_V6B
    const overlay = ensureModal();
    const summary = overlay.querySelector("[data-wylyn-print-summary]");
    const modalStatus = overlay.querySelector("[data-wylyn-print-modal-status]");
    const confirm = overlay.querySelector("[data-wylyn-print-confirm]");

    overlay.hidden = false;
    document.body.classList.add("wylyn-print-modal-open");
    confirm.disabled = true;
    confirm.onclick = null;
    confirm.textContent = "Confirmer et imprimer";
    modalStatus.className = "wylyn-print-modal-status";
    modalStatus.textContent = "Contrôles en direct…";
    summary.innerHTML = `<div class="wylyn-preflight-v6a-banner"><strong>Vérification avant impression</strong><br>Aucun lancement sans validation complète.</div>`;

    try {
      const queueId = await ensureQueueItem();
      const params = new URLSearchParams();

      if (Number(context?.library_file_id) > 0) {
        params.set("expected_library_file_id", String(context.library_file_id));
      }
      if (Number(context?.job_id) > 0) {
        params.set("expected_job_id", String(context.job_id));
      }

      const response = await fetch(
        "/api/mobile/queue/" + queueId + "/preflight?" + params.toString(),
        {method:"GET", cache:"no-store", headers:{"Accept":"application/json"}}
      );
      const result = await responseJson(response);
      if (!response.ok) throw new Error(result?.detail || "Impossible d’effectuer la vérification avant impression.");

      const profiles = context?.profile_names?.length ? context.profile_names : currentProfileNames();
      const printer = result?.printer || {};
      const file = result?.file || {};
      const queue = result?.queue || {};
      const ams = Array.isArray(result?.ams) ? result.ams : [];
      const checks = Array.isArray(result?.checks) ? result.checks : [];

      const amsText = ams.length
        ? ams.map((slot) => {
            const mappingValue = Number(slot?.mapping_value);
            const isExternal = mappingValue === 254 || mappingValue === 255;
            const number = slot?.physical_slot ?? (mappingValue + 1);
            const pieces = [
              isExternal ? "Porte-bobine extérieur" : "AMS " + number,
              slot?.material,
              slot?.subtype,
            ].filter(Boolean);
            if (Number.isFinite(Number(slot?.remaining_g))) pieces.push(Number(slot.remaining_g).toFixed(0) + " g");
            return pieces.join(" — ");
          }).join(" / ")
        : "Aucun slot AMS résolu";

      // WYLYN3D_AUTOREFILL_MODAL_V6C
      const autorefill =
        (
          result?.autorefill
          &&
          typeof result.autorefill === "object"
        )
          ? result.autorefill
          : {};

      const autorefillGroups =
        Array.isArray(autorefill?.groups)
          ? autorefill.groups
          : [];

      const autorefillText =
        autorefill?.used_for_job
          ? autorefillGroups
              .map((group) => {
                const primary = group?.primary || {};
                const backups =
                  Array.isArray(group?.backups)
                    ? group.backups
                    : [];

                const chain = [
                  (
                    "AMS "
                    + primary?.physical_slot
                    + " — "
                    + Number(
                        primary?.remaining_g || 0
                      ).toFixed(0)
                    + " g"
                  ),
                  ...backups.map(
                    (backup) =>
                      (
                        "AMS "
                        + backup?.physical_slot
                        + " — "
                        + Number(
                            backup?.remaining_g || 0
                          ).toFixed(0)
                        + " g"
                      )
                  ),
                ].join(" + ");

                return (
                  chain
                  + " = "
                  + Number(
                      group?.secured_total_g || 0
                    ).toFixed(0)
                  + " g"
                );
              })
              .join(" / ")
          : "";

      const requiredText = Number.isFinite(Number(file?.required_grams))
        ? Number(file.required_grams).toFixed(1) + " g"
        : "inconnue";
      const bedText = queue?.bed_type || file?.bed_type || "inconnu";
      const plateText = Number(queue?.plate_id) > 0 ? "Plateau n°" + queue.plate_id : "indéterminé";
      const rawPrinterState = String(printer?.state || "");
      const blockingChecks = checks.filter((check) => check?.blocking !== false);
      const passedCount = blockingChecks.filter((check) => check?.ok === true).length;

      const checkHtml = checks.map((check) => {
        const ok = check?.ok === true;
        const nonBlocking = check?.blocking === false;
        return `<div class="wylyn-preflight-v6a-check ${ok ? "ok" : "bad"}"><strong>${ok ? "✅" : "❌"} ${mwEscapeHtml(check?.label || check?.key || "Contrôle")}${nonBlocking ? " (informatif)" : ""}</strong><small>${mwEscapeHtml(check?.detail || "")}</small></div>`;
      }).join("");

      const stateNote = rawPrinterState.toLowerCase() === "failed"
        ? "Bambuddy conserve l’état FAILED du travail précédent. Wylyn3D ne l’utilise pas seul pour autoriser le lancement."
        : "";

      summary.innerHTML = `
        <div class="wylyn-preflight-v6a-banner"><strong>Prêt à imprimer — pré-vol V6</strong><br>${mwEscapeHtml(passedCount + "/" + blockingChecks.length + " contrôles obligatoires validés")}</div>
        <div class="wylyn-preflight-v6a-summary">
          <div class="wylyn-preflight-v6a-row"><strong>Imprimante</strong><span>${mwEscapeHtml(printer?.name || "Imprimante")}${rawPrinterState ? " — état " + mwEscapeHtml(rawPrinterState) : ""}</span></div>
          <div class="wylyn-preflight-v6a-row"><strong>Fichier</strong><span>#${mwEscapeHtml(String(file?.library_file_id || context?.library_file_id || "?"))}</span></div>
          <div class="wylyn-preflight-v6a-row"><strong>Plateau modèle</strong><span>${mwEscapeHtml(plateText)}</span></div>
          <div class="wylyn-preflight-v6a-row"><strong>Profil filament</strong><span>${mwEscapeHtml(profiles.join(" / ") || "Non précisé")}</span></div>
          <div class="wylyn-preflight-v6a-row"><strong>Matière</strong><span>${mwEscapeHtml((file?.required_types || []).join(" / ") || "inconnue")} — ${mwEscapeHtml(requiredText)}</span></div>
          <div class="wylyn-preflight-v6a-row"><strong>Bobine réelle</strong><span>${mwEscapeHtml(amsText)}</span></div>
          ${
            autorefill?.used_for_job
              ? `
                <div class="wylyn-preflight-v6a-row">
                  <strong>Auto-Refill</strong>
                  <span>
                    ✅ ${mwEscapeHtml(autorefillText)}
                  </span>
                </div>
              `
              : ""
          }
          <div class="wylyn-preflight-v6a-row"><strong>Plateau physique requis</strong><span>${mwEscapeHtml(bedText)}</span></div>
        </div>
        ${stateNote ? `<div class="wylyn-preflight-v6a-banner">ℹ️ ${mwEscapeHtml(stateNote)}</div>` : ""}
        <details><summary>Voir les ${checks.length} contrôles détaillés</summary><div class="wylyn-preflight-v6a-checks">${checkHtml}</div></details>
        <label class="wylyn-preflight-v6a-bed-confirm"><input type="checkbox" data-wylyn-physical-bed-confirm-v6b><span>J’ai vérifié que le plateau physique installé correspond bien à <strong>${mwEscapeHtml(bedText)}</strong>.</span></label>
        <button type="button" class="wylyn-preflight-v6a-refresh" data-wylyn-preflight-refresh-v6b>Actualiser les contrôles</button>`;

      summary.querySelector("[data-wylyn-preflight-refresh-v6b]")?.addEventListener("click", openModal);
      const checkbox = summary.querySelector("[data-wylyn-physical-bed-confirm-v6b]");
      const technicalOk = result?.ok === true && printer?.awaiting_plate_clear !== true;
      const blockingFailures = Array.isArray(result?.blocking_failures)
        ? result.blocking_failures.map((value) => String(value || "").trim())
        : [];
      const waitingFailureKeys = new Set([
        "printer_not_busy",
        "plate_clear",
      ]);
      const waitingOnly = !technicalOk &&
        blockingFailures.length > 0 &&
        blockingFailures.every((key) => waitingFailureKeys.has(key));

      const updateConfirmState = () => {
        confirm.disabled = !technicalOk || checkbox?.checked !== true;
      };
      checkbox?.addEventListener("change", updateConfirmState);
      updateConfirmState();

      // WYLYN3D_VERIFICATION_QUEUE_FALLBACK_V1
      if (waitingOnly) {
        const bedConfirmation = checkbox?.closest("label");
        if (bedConfirmation) bedConfirmation.hidden = true;

        confirm.disabled = false;
        confirm.textContent = "Conserver dans la file d’attente";
        modalStatus.className = "wylyn-print-modal-status";
        modalStatus.textContent = blockingFailures.includes("printer_not_busy")
          ? "La P1S imprime déjà. Ce fichier peut rester dans la file Bambuddy."
          : "Le plateau précédent doit être libéré. Ce fichier peut rester dans la file Bambuddy.";

        confirm.onclick = () => {
          const queuedName = String(
            context?.filename ||
            context?.name ||
            `Fichier #${queueId}`
          );

          saveContext({
            ...context,
            queue_item_id: queueId,
            state: "queued",
            queued_at: context?.queued_at || new Date().toISOString(),
          });

          closeModal();
          window.dispatchEvent(new CustomEvent(
            "wylyn3d:start-progress-v1",
            {detail:{
              state:"queued",
              queueId,
              message:`${queuedName} est conservé dans la file Bambuddy. Aucun démarrage automatique.`
            }}
          ));

          const revealQueueItem = () => {
            const manager = document.getElementById("wylyn3dQueueManagerV1");
            if (!manager) return;
            const item = manager.querySelector(`[data-item-id="${queueId}"]`);
            const target = item || manager;
            target.scrollIntoView({behavior:"smooth", block:item ? "center" : "start"});
            if (item?.animate) {
              item.animate(
                [
                  {boxShadow:"0 0 0 0 rgba(77, 181, 245, 0)"},
                  {boxShadow:"0 0 0 5px rgba(77, 181, 245, .8)"},
                  {boxShadow:"0 0 0 0 rgba(77, 181, 245, 0)"},
                ],
                {duration:1800, iterations:2}
              );
            }
          };

          setTimeout(revealQueueItem, 250);
          setTimeout(revealQueueItem, 900);
        };
        return;
      }

      if (!technicalOk) {
        modalStatus.className = "wylyn-print-modal-status error";
        modalStatus.textContent = printer?.awaiting_plate_clear === true
          ? "En attente : plateau à libérer. Aucune demande de démarrage n’a été transmise."
          : "Vérification bloquée : corrige les contrôles en rouge.";
      } else {
        modalStatus.className = "wylyn-print-modal-status";
        modalStatus.textContent = "Vérification réussie. Confirme le plateau physique pour autoriser l’impression.";
      }

      confirm.onclick = async () => {
        if (confirm.disabled || checkbox?.checked !== true) return;
        const targetPrinter = Number(printer?.id || queue?.printer_id || 0);
        if (!window.w3RequireBridgePrinter?.('démarrage')) return;
        if (!window.w3RequireMatchingPrinter?.(targetPrinter, 'démarrage')) return;
        if (context?.printer_id && Number(context.printer_id) !== targetPrinter) {
          window.alert('La tâche préparée et la file ne ciblent pas la même imprimante. Démarrage bloqué.');
          return;
        }

        const reallyConfirmed =
          window.confirm(
            `Confirmer l’impression de ce fichier ?

Wylyn3D va refaire tous les contrôles côté serveur puis transmettre le démarrage à Bambuddy.

Le contrôle de quantité filament ne sera pas contourné.`
          );

        if (!reallyConfirmed) return;

        confirm.disabled = true;
        checkbox.disabled = true;
        modalStatus.className = "wylyn-print-modal-status";
        modalStatus.textContent = "Dernière vérification côté serveur…";

        const startParams = new URLSearchParams();
        if (Number(context?.library_file_id) > 0) startParams.set("expected_library_file_id", String(context.library_file_id));
        if (Number(context?.job_id) > 0) startParams.set("expected_job_id", String(context.job_id));
        startParams.set("physical_bed_confirmed", "true");
        startParams.set("expected_printer_id", String(targetPrinter));

        const startResponse = await fetch(
          "/api/mobile/queue/" + queueId + "/start-safe-v6?" + startParams.toString(),
          {method:"POST", headers:{"Accept":"application/json"}}
        );
        const startResult = await responseJson(startResponse);

        if (!startResponse.ok) {
          modalStatus.className = "wylyn-print-modal-status error";
          modalStatus.textContent = startResult?.detail || "Démarrage refusé par la vérification de sécurité.";
          checkbox.disabled = false;
          updateConfirmState();
          return;
        }

        saveContext({...context, queue_item_id:queueId, state:"start_requested", start_requested_at:new Date().toISOString()});

        // WYLYN3D_START_PROGRESS_UI_V1
        closeModal();
        window.dispatchEvent(new CustomEvent(
          "wylyn3d:start-progress-v1",
          {detail:{
            state:"accepted",
            queueId,
            message:"Démarrage accepté par Bambuddy — préparation de l’impression…"
          }}
        ));
        modalStatus.className = "wylyn-print-modal-status";
        modalStatus.textContent = "Transmis à Bambuddy — en attente de confirmation réelle…";

        let observedPrinting = false;
        for (let attempt = 0; attempt < 15; attempt += 1) {
          await new Promise((resolve) => setTimeout(resolve, 2000));
          const liveResponse = await fetch(
            "/api/mobile/queue/active?printer_id=" + Number(targetPrinter),
            {method:"GET", cache:"no-store", headers:{"Accept":"application/json"}}
          );
          if (!liveResponse.ok) continue;
          const live = await responseJson(liveResponse);
          const liveQueueState = String(live?.queue?.status || "").toLowerCase();
          const livePrinterState = String(live?.printer?.state || "").toLowerCase();
          const liveStage = String(
            live?.printer?.stg_cur_name ||
            live?.printer?.stage ||
            live?.printer?.state ||
            live?.queue?.status ||
            "préparation en cours"
          );
          window.dispatchEvent(new CustomEvent(
            "wylyn3d:start-progress-v1",
            {detail:{
              state:"preparing",
              queueId,
              message:"Préparation P1S — " + liveStage
            }}
          ));

          if (liveQueueState === "printing" || livePrinterState === "printing" || livePrinterState === "running") {
            observedPrinting = true;
            modalStatus.className = "wylyn-print-modal-status";
            modalStatus.textContent = "✅ Impression réellement démarrée.";
            confirm.textContent = "Impression démarrée";
            saveContext({...context, queue_item_id:queueId, state:"printing", printing_observed_at:new Date().toISOString()});
            window.dispatchEvent(new CustomEvent(
              "wylyn3d:start-progress-v1",
              {detail:{
                state:"printing",
                queueId,
                message:"La P1S a confirmé le démarrage. Les contrôles Pause et STOP sont disponibles."
              }}
            ));
            break;
          }

          if (live?.printer?.awaiting_plate_clear === true) {
            modalStatus.className = "wylyn-print-modal-status error";
            modalStatus.textContent = "En attente : plateau à libérer.";
            window.dispatchEvent(new CustomEvent(
              "wylyn3d:start-progress-v1",
              {detail:{
                state:"error",
                queueId,
                message:"La P1S attend la libération du plateau précédent."
              }}
            ));
            break;
          }
        }

        if (!observedPrinting) {
          confirm.textContent = "Démarrage transmis";
          if (!modalStatus.textContent.includes("plateau à libérer")) {
            modalStatus.textContent = "Transmis à Bambuddy. L’impression n’est pas encore confirmée comme démarrée.";
            window.dispatchEvent(new CustomEvent(
              "wylyn3d:start-progress-v1",
              {detail:{
                state:"transmitted",
                queueId,
                message:"Démarrage transmis. La P1S poursuit sa préparation ; son état reste visible dans les contrôles imprimante."
              }}
            ));
          }
        }
      };

      saveContext({...context, queue_item_id:queueId, state:"queued", last_preflight_v6b:result, preflight_checked_at:new Date().toISOString()});
    } catch (error) {
      confirm.disabled = true;
      modalStatus.className = "wylyn-print-modal-status error";
      modalStatus.textContent = error?.message || "Vérification avant impression impossible.";
    }
  }


  async function responseJson(
    response
  ) {
    return response.json()
      .catch(() => ({}));
  }


  async function ensureQueueItem() {
    if (!window.w3RequireBridgePrinter?.('préparation')) throw new Error('Imprimante cible non confirmée.');
    const expectedPrinter = Number(window.w3SelectedPrinterId?.() || 0);
    if (context?.printer_id && Number(context.printer_id) !== expectedPrinter) {
      throw new Error('Le travail préparé cible une autre imprimante. Reprends la préparation pour la bonne machine.');
    }
    const existingId = Number(
      context?.queue_item_id
    );

    if (
      Number.isInteger(existingId) &&
      existingId > 0
    ) {
      return existingId;
    }

    const response = await fetch(
      "/api/mobile/queue/prepared",
      {
        method: "POST",
        headers: {
          "Content-Type":
            "application/json",
        },
        body: JSON.stringify({
          library_file_id:
            context.library_file_id,
          printer_id:
            context.printer_id || window.w3BridgePrinterId?.() || 0,
          plate_id:
            context.plate_id,
          ams_mapping:
            context.ams_mapping,
        }),
      }
    );

    const result =
      await responseJson(response);

    if (!response.ok) {
      throw new Error(
        result?.detail ||
        (
          "Bambuddy a refusé " +
          "l’ajout à la file."
        )
      );
    }

    const queueId = Number(
      result?.queue_item_id ||
      result?.id
    );

    if (
      !Number.isInteger(queueId) ||
      queueId <= 0
    ) {
      throw new Error(
        "Bambuddy n’a pas retourné l’identifiant de la file."
      );
    }

    saveContext({
      ...context,
      queue_item_id:
        queueId,
      state: "queued",
      queued_at:
        new Date().toISOString(),
    });

    return queueId;
  }


  async function addToQueue(
    button,
    status
  ) {
    button.disabled = true;
    button.textContent =
      "Ajout à la file…";

    status.textContent =
      "Transmission à Bambuddy…";

    try {
      const queueId =
        await ensureQueueItem();

      showMessage(
        (
          "Fichier ajouté à la file " +
          "Bambuddy. " +
          "Aucune impression lancée."
        ),
        "success"
      );

      saveContext({
        ...context,
        queue_item_id:
          queueId,
        state: "queued",
      });
    }
    catch (error) {
      button.disabled = false;
      button.textContent =
        "Ajouter à la file";

      const message =
        error?.message ||
        (
          "Impossible d’ajouter " +
          "le fichier à la file."
        );

      status.className =
        (
          "wylyn-queue-v5-status " +
          "error"
        );

      status.textContent =
        message;

      showMessage(
        message,
        "error"
      );
    }
  }


  // WYLYN3D_SECURITY_PHASE1: l'ancien bouton ne doit jamais passer
  // par /api/mobile/queue/{id}/start sans le prevol V6.
  async function startNow() {
    return await openModal();
  }


  function createPanel() {
    const panel =
      document.createElement("div");

    panel.className =
      "wylyn-queue-v5-card";

    panel.dataset.wylynQueueV5 =
      "1";

    if (!context) {
      return panel;
    }

    if (
      context.state === "slicing"
    ) {
      panel.innerHTML = `
        <strong>
          Préparation en cours
        </strong>

        <p>
          Les actions apparaîtront lorsque
          Bambuddy aura enregistré le
          fichier tranché.
        </p>
      `;

      return panel;
    }

    if (
      context.state === "error"
    ) {
      panel.classList.add("error");

      panel.innerHTML = `
        <strong>
          Fichier préparé indisponible
        </strong>

        <p>
          ${mwEscapeHtml(
            context.error ||
            "Une donnée de préparation manque."
          )}
        </p>
      `;

      return panel;
    }

    if (
      context.state ===
      "start_requested"
    ) {
      panel.innerHTML = `
        <strong>
          Démarrage transmis
        </strong>

        <p>
          Bambuddy a accepté la demande.
          La file prend maintenant en charge
          le lancement sur l’imprimante.
        </p>
      `;

      return panel;
    }

    if (
      ![
        "ready",
        "queued",
      ].includes(
        context.state
      )
    ) {
      return panel;
    }

    const queued =
      context.state === "queued" &&
      Number(
        context.queue_item_id
      ) > 0;

    panel.innerHTML = `
      <strong>
        Fichier prêt
      </strong>

      <p>
        Le fichier préparé peut être placé
        dans la file ou démarré après
        confirmation.
      </p>

      <div
        class="wylyn-queue-v5-actions"
      >
        <button
          type="button"
          class="mw-primary-button"
          data-wylyn-add-queue-v5
          ${queued ? "disabled" : ""}
        >
          ${
            queued
              ? "Dans la file"
              : "Ajouter à la file"
          }
        </button>

        <button
          type="button"
          class="wylyn-print-now-button"
          data-wylyn-print-now-v5
        >
          Imprimer maintenant
        </button>
      </div>

      <a
        class="wylyn-queue-v5-bambuddy-link"
        data-wylyn-queue-bambuddy-link
        href="#"
        target="_blank"
        rel="noopener"
        hidden
      >
        Ouvrir dans Bambuddy →
      </a>

      <p
        class="wylyn-queue-v5-status"
        data-wylyn-queue-v5-status
      >
        ${
          queued
            ? (
                "En attente dans Bambuddy" +
                (
                  context.queue_item_id
                    ? (
                        " — élément n°" +
                        context.queue_item_id +
                        "."
                      )
                    : "."
                )
              )
            : (
                "Aucune impression " +
                "n’est lancée."
              )
        }
      </p>
    `;

    const addButton =
      panel.querySelector(
        "[data-wylyn-add-queue-v5]"
      );

    const printButton =
      panel.querySelector(
        "[data-wylyn-print-now-v5]"
      );

    const status =
      panel.querySelector(
        "[data-wylyn-queue-v5-status]"
      );

    addButton?.addEventListener(
      "click",
      () => addToQueue(
        addButton,
        status
      )
    );

// WYLYN3D_MULTI_PLATE_RESUME_V1
async function mwGoEnsureSinglePlateContext() {
  const currentPlateId = Number(
    context?.plate_id
  );

  const alreadyQueued = Number(
    context?.queue_item_id
  ) > 0;

  if (
    alreadyQueued ||
    (Number.isInteger(currentPlateId) && currentPlateId > 0)
  ) {
    return true;
  }

  if (!(Number(context?.library_file_id) > 0)) {
    return true;
  }

  const overlay = mwGoEnsurePlateChoiceModal();
  const select = overlay.querySelector(
    "[data-wylyn-plate-choice-select]"
  );
  const confirmBtn = overlay.querySelector(
    "[data-wylyn-plate-choice-confirm]"
  );
  const cancelBtn = overlay.querySelector(
    "[data-wylyn-plate-choice-cancel]"
  );
  const statusEl = overlay.querySelector(
    "[data-wylyn-plate-choice-status]"
  );

  statusEl.textContent = "Préparation du lot de plateaux…";
  select.innerHTML = "";
  select.disabled = true;
  confirmBtn.disabled = true;
  overlay.hidden = false;

  let cancelled = false;
  cancelBtn.onclick = () => {
    cancelled = true;
    overlay.hidden = true;
  };

  let batchId = Number(context?.batch_id);

  try {
    if (!(batchId > 0)) {
      const createResponse = await fetch(
        "/api/mobile/slice-batches",
        {
          method: "POST",
          headers: {
            "Content-Type": "application/json",
          },
          body: JSON.stringify({
            library_file_id: context.library_file_id,
            job_id: context.job_id || null,
            pipeline_id: context.pipeline_id || null,
            pipeline_name: context.pipeline_name || null,
            target_printer_id: context.printer_id || null,
            ams_mapping: context.ams_mapping || [],
          }),
        }
      );

      const createData = await createResponse
        .json()
        .catch(() => ({}));

      if (!createResponse.ok) {
        throw new Error(
          createData?.detail ||
          "Impossible de préparer le lot de plateaux."
        );
      }

      batchId = Number(createData.batch_id);

      saveContext({
        ...context,
        batch_id: batchId,
      });
    }

    const listResponse = await fetch(
      `/api/mobile/slice-batches?library_file_id=${
        context.library_file_id
      }`
    );

    const listData = await listResponse
      .json()
      .catch(() => ({}));

    const batch = (listData.batches || []).find(
      (item) => Number(item.id) === batchId
    );

    const plates = batch?.plates || [];

    if (!plates.length) {
      throw new Error(
        "Aucun plateau disponible dans ce lot."
      );
    }

    select.innerHTML = plates
      .map((plate) => {
        const label =
          plate.status === "printed"
            ? `Plateau n°${plate.plate_id} — déjà imprimé`
            : plate.status === "queued"
            ? `Plateau n°${plate.plate_id} — déjà en file`
            : `Plateau n°${plate.plate_id}`;

        return `<option value="${plate.plate_id}">${
          mwEscapeHtml(label)
        }</option>`;
      })
      .join("");

    select.disabled = false;
    confirmBtn.disabled = false;
    statusEl.textContent =
      "Choisis le plateau à imprimer.";
  } catch (error) {
    statusEl.textContent =
      error?.message ||
      "Erreur lors de la préparation du lot.";
    return false;
  }

  if (cancelled) {
    return false;
  }

  return new Promise((resolve) => {
    confirmBtn.onclick = async () => {
      const chosenPlateId = Number(select.value);

      confirmBtn.disabled = true;
      statusEl.textContent = "Mise en file…";

      try {
        const queueResponse = await fetch(
          `/api/mobile/slice-batches/${batchId}` +
          `/plates/${chosenPlateId}/queue`,
          {
            method: "POST",
            headers: {
              "Content-Type": "application/json",
            },
            body: JSON.stringify({
              printer_id: context.printer_id || null,
            }),
          }
        );

        const queueData = await queueResponse
          .json()
          .catch(() => ({}));

        if (!queueResponse.ok) {
          throw new Error(
            queueData?.detail ||
            "Échec de la mise en file du plateau choisi."
          );
        }

        saveContext({
          ...context,
          plate_id: chosenPlateId,
          queue_item_id: queueData.queue_item_id,
        });

        overlay.hidden = true;
        resolve(true);
      } catch (error) {
        statusEl.textContent =
          error?.message ||
          "Échec de la mise en file.";
        confirmBtn.disabled = false;
      }
    };
  });
}


function mwGoEnsurePlateChoiceModal() {
  let overlay = document.getElementById(
    "wylynPlateChoiceOverlay"
  );

  if (overlay) {
    return overlay;
  }

  overlay = document.createElement("div");
  overlay.id = "wylynPlateChoiceOverlay";
  overlay.hidden = true;
  overlay.className = "wylyn-print-confirm-overlay";

  overlay.innerHTML = `
    <div
      class="wylyn-print-confirm-modal"
      role="dialog"
      aria-modal="true"
      aria-labelledby="wylynPlateChoiceTitle"
    >
      <h2 id="wylynPlateChoiceTitle">
        Choisir le plateau à imprimer
      </h2>

      <p
        class="wylyn-print-modal-status"
        data-wylyn-plate-choice-status
      ></p>

      <select data-wylyn-plate-choice-select></select>

      <div class="wylyn-print-confirm-actions">
        <button
          type="button"
          data-wylyn-plate-choice-cancel
        >
          Annuler
        </button>

        <button
          type="button"
          class="mw-primary-button"
          data-wylyn-plate-choice-confirm
        >
          Continuer
        </button>
      </div>
    </div>
  `;

  document.body.appendChild(overlay);
  return overlay;
}


async function mwGoPrintNowHandler() {
  const proceed = await mwGoEnsureSinglePlateContext();

  if (proceed) {
    await openModal();
  }
}


    printButton?.addEventListener(
      "click",
      mwGoPrintNowHandler
    );

    return panel;
  }


  function renderPanel() {
    document
      .querySelectorAll(
        (
          "[data-wylyn-queue-v4]," +
          "[data-wylyn-queue-v5]"
        )
      )
      .forEach(
        (element) =>
          element.remove()
      );

    if (!context) {
      return;
    }

    const container =
      targetContainer();

    if (!container) {
      return;
    }

    const panel =
      createPanel();

    insertAfterPrepareButton(
      panel,
      container
    );

    fillQueueBambuddyLink(panel);
  }

  async function fillQueueBambuddyLink(panel) {
    const link = panel.querySelector(
      "[data-wylyn-queue-bambuddy-link]"
    );

    if (!link) {
      return;
    }

    try {
      const response = await fetch(
        "/api/mobile/queue-manager/info",
        { cache: "no-store" }
      );
      const info = await response.json();

      if (
        /^https?:\/\//i.test(
          String(info?.bambuddy_url || "")
        )
      ) {
        link.href = info.bambuddy_url + "/queue";
        link.hidden = false;
      }
    } catch (_) {
      // Le lien reste masque si l'info est indisponible.
    }
  }


  function capturePrepare(
    body,
    result
  ) {
    const jobId =
      positiveInteger(
        result,
        [
          "job_id",
          "slice_job_id",
        ]
      );

    const responseMapping =
      integerArray(
        result,
        ["ams_mapping"]
      );

    const bodyMapping =
      integerArray(
        body,
        ["ams_mapping"]
      );

    const plateId = Number(
      body?.plate ??
      result?.plate
    );

    saveContext({
      version: 5,
      target: {
        ...activeTarget,
      },
      state: "slicing",
      job_id: jobId,
      library_file_id: null,
      queue_item_id: null,
      printer_id:
        positiveInteger(
          result,
          [
            "target_printer_id",
            "printer_id",
          ]
        ) || Number(window.w3BridgePrinterId?.() || 0),
      plate_id:
        (
          Number.isInteger(plateId) &&
          plateId >= 0
        )
          ? plateId
          : null,
      ams_mapping:
        (
          responseMapping.length
            ? responseMapping
            : (
                bodyMapping.length
                  ? bodyMapping
                  : currentAmsMapping()
              )
        ),
      profile_names:
        currentProfileNames(),
      ams_summary:
        currentAmsSummary(),
      created_at:
        new Date().toISOString(),
    });
  }


  function captureSliceJob(
    path,
    result
  ) {
    const pathJobId = Number(
      String(path)
        .split("/")
        .at(-1)
    );

    const responseJobId =
      positiveInteger(
        result,
        [
          "job_id",
          "slice_job_id",
          "id",
        ]
      );

    const jobId =
      (
        Number.isInteger(pathJobId) &&
        pathJobId > 0
      )
        ? pathJobId
        : responseJobId;

    if (
      context?.job_id &&
      jobId &&
      context.job_id !== jobId
    ) {
      return;
    }

    const libraryFileId =
      positiveInteger(
        result,
        [
          "sliced_library_file_id",
          "output_library_file_id",
          "result_library_file_id",
          "generated_library_file_id",
          "destination_library_file_id",
        ]
      );

    const status =
      stringValue(
        result,
        [
          "status",
          "state",
        ]
      );

    if (libraryFileId) {
      const mapping =
        context?.ams_mapping?.length
          ? context.ams_mapping
          : currentAmsMapping();

      if (!mapping.length) {
        saveContext({
          ...(context || {}),
          job_id:
            jobId ||
            context?.job_id ||
            null,
          library_file_id:
            libraryFileId,
          state: "error",
          error:
            (
              "Le fichier est prêt, mais " +
              "la bobine AMS sélectionnée " +
              "n’a pas été retrouvée."
            ),
        });

        return;
      }

      saveContext({
        ...(context || {}),
        job_id:
          jobId ||
          context?.job_id ||
          null,
        library_file_id:
          libraryFileId,
        ams_mapping:
          mapping,
        state: "ready",
        completed_at:
          new Date().toISOString(),
      });

      return;
    }

    if (statusIsComplete(status)) {
      saveContext({
        ...(context || {}),
        job_id:
          jobId ||
          context?.job_id ||
          null,
        state: "error",
        error:
          (
            "Bambuddy indique que le " +
            "tranchage est terminé, mais " +
            "l’identifiant du fichier " +
            "préparé est absent."
          ),
      });
    }
  }


  const originalFetch =
    window.fetch.bind(window);

  // WYLYN3D_QUEUE_REAL_SYNC_V1
  // Le statut « Dans la file » ne doit jamais dépendre uniquement
  // du localStorage du téléphone. Bambuddy reste la source de vérité.
  let queueSyncBusy = false;

  function queueItemsFromResponse(
    raw
  ) {
    const value = parseJson(raw);

    if (Array.isArray(value)) {
      return value.filter(
        (item) =>
          item &&
          typeof item === "object"
      );
    }

    if (
      !value ||
      typeof value !== "object"
    ) {
      return [];
    }

    for (
      const key
      of [
        "items",
        "queue",
        "results",
        "data",
      ]
    ) {
      const candidate =
        parseJson(value[key]);

      if (Array.isArray(candidate)) {
        return candidate.filter(
          (item) =>
            item &&
            typeof item === "object"
        );
      }

      if (
        candidate &&
        typeof candidate === "object"
      ) {
        const nested =
          queueItemsFromResponse(
            candidate
          );

        if (nested.length) {
          return nested;
        }
      }
    }

    return [];
  }


  async function syncQueueState() {
    if (
      queueSyncBusy ||
      !context ||
      context.state !== "queued"
    ) {
      return;
    }

    const queueId = Number(
      context.queue_item_id
    );

    if (
      !Number.isInteger(queueId) ||
      queueId <= 0
    ) {
      return;
    }

    queueSyncBusy = true;

    try {
      const response =
        await originalFetch(
          "/api/bambuddy/queue",
          {
            method: "GET",
            cache: "no-store",
            headers: {
              "Accept":
                "application/json",
            },
          }
        );

      if (!response.ok) {
        return;
      }

      const payload =
        await responseJson(
          response
        );

      const items =
        queueItemsFromResponse(
          payload
        );

      const item =
        items.find(
          (candidate) =>
            Number(
              candidate?.id ??
              candidate?.queue_item_id
            ) === queueId
        ) || null;

      const bambuddyState =
        String(
          item?.status ??
          item?.state ??
          ""
        )
          .trim()
          .toLowerCase();

      const terminalStates =
        new Set([
          "cancelled",
          "canceled",
          "completed",
          "failed",
          "deleted",
          "removed",
          "stopped",
        ]);

      const shouldRelease =
        (
          !item ||
          terminalStates.has(
            bambuddyState
          )
        );

      if (!shouldRelease) {
        return;
      }

      const previousId =
        queueId;

      saveContext({
        ...context,
        queue_item_id: null,
        state: "ready",
        queue_synced_at:
          new Date().toISOString(),
        previous_queue_item_id:
          previousId,
        previous_queue_state:
          bambuddyState ||
          "absent",
      });

      showMessage(
        (
          "La file Bambuddy a été synchronisée. " +
          "Le fichier peut être ajouté de nouveau."
        ),
        "success"
      );
    }
    catch {
      // Une panne temporaire de lecture ne doit jamais
      // modifier l'état local ni lancer quoi que ce soit.
    }
    finally {
      queueSyncBusy = false;
    }
  }


  window.fetch = async function(
    input,
    init = {}
  ) {
    const path =
      typeof input === "string"
        ? input
        : input?.url || "";

    const isPrepare =
      /^\/api\/mobile\/pipelines\/\d+\/prepare$/
        .test(path);

    if (isPrepare) {
      saveContext(null);
    }

    const response =
      await originalFetch(
        input,
        init
      );

    if (
      isPrepare ||
      /^\/api\/mobile\/slice-jobs\/\d+$/
        .test(path)
    ) {
      const cloned =
        response.clone();

      cloned.json()
        .then((result) => {
          if (isPrepare) {
            capturePrepare(
              requestBody(init),
              result
            );
          }
          else {
            captureSliceJob(
              path,
              result
            );
          }
        })
        .catch(() => {
          // La réponse normale reste inchangée.
        });
    }

    return response;
  };


  document.addEventListener(
    "click",
    (event) => {
      const button =
        event.target?.closest?.(
          "button"
        );

      const target =
        targetFromClick(button);

      if (target) {
        activeTarget = target;
      }
    },
    true
  );


  // WYLYN3D_RESUME_MODAL_BRIDGE_V1
  window.__wylyn3dResumeQueueV6 =
    async function(resumeContext) {
      const previous =
        (
          context &&
          typeof context === "object"
        )
          ? context
          : {};

      saveContext({
        ...previous,
        ...resumeContext,
        state: "queued",
      });

      await openModal();
    };


  function initialise() {
    ensureModal();
    renderPanel();

    // Synchronisation immédiate au chargement, puis périodique.
    // Bambuddy est la source de vérité pour l'état de file.
    syncQueueState();

    window.setInterval(
      renderPanel,
      1000
    );

    window.setInterval(
      syncQueueState,
      4000
    );
  }


  if (
    document.readyState === "loading"
  ) {
    document.addEventListener(
      "DOMContentLoaded",
      initialise,
      {
        once: true,
      }
    );
  }
  else {
    initialise();
  }


  if (
    !document.getElementById(
      "wylynQueueActionV5Styles"
    )
  ) {
    const style =
      document.createElement("style");

    style.id =
      "wylynQueueActionV5Styles";

    style.textContent = `
      .wylyn-queue-v5-card {
        margin: 16px 0;
        padding: 15px;
        border: 1px solid
          rgba(120, 145, 170, 0.42);
        border-radius: 14px;
      }

      .wylyn-queue-v5-card.error {
        border-color:
          rgba(255, 115, 115, 0.8);
      }

      .wylyn-queue-v5-card p {
        line-height: 1.4;
      }

      .wylyn-queue-v5-actions {
        display: grid;
        gap: 10px;
      }

      .wylyn-queue-v5-actions button {
        width: 100%;
      }

      .wylyn-print-now-button {
        min-height: 48px;
        border-radius: 14px;
        border: 1px solid
          rgba(85, 213, 138, 0.85);
        background:
          rgba(85, 213, 138, 0.12);
        color: inherit;
        font-weight: 700;
      }

      .wylyn-queue-v5-status {
        margin: 10px 0 0;
      }

      .wylyn-queue-v5-status.error {
        color: #ff7373;
      }

      .wylyn-print-confirm-overlay {
        position: fixed;
        inset: 0;
        z-index: 9999;
        display: flex;
        align-items: center;
        justify-content: center;
        padding: 18px;
        background:
          rgba(0, 0, 0, 0.72);
      }

      .wylyn-print-confirm-overlay[hidden] {
        display: none;
      }

      .wylyn-print-confirm-modal {
        width: min(100%, 520px);
        max-height: 88vh;
        overflow: auto;
        padding: 20px;
        border: 1px solid
          rgba(85, 213, 138, 0.55);
        border-radius: 18px;
        background: #111820;
        color: #f4f7fb;
        box-shadow:
          0 20px 70px
          rgba(0, 0, 0, 0.55);
      }

      .wylyn-print-confirm-modal h2 {
        margin-top: 0;
      }

      .wylyn-print-summary dl {
        margin: 0;
      }

      .wylyn-print-summary dl > div {
        padding: 10px 0;
        border-bottom: 1px solid
          rgba(120, 145, 170, 0.22);
      }

      .wylyn-print-summary dt {
        color: #aeb8c7;
        font-size: 0.9rem;
      }

      .wylyn-print-summary dd {
        margin: 4px 0 0;
        font-weight: 650;
      }

      .wylyn-print-warning {
        line-height: 1.45;
        color: #e9bd5a;
      }

      .wylyn-print-modal-status {
        line-height: 1.4;
      }

      .wylyn-print-modal-status.error {
        color: #ff7373;
      }

      .wylyn-queue-v5-bambuddy-link {
      display: block;
      margin-top: 8px;
      text-align: center;
      color: #5ab1ff;
      font-weight: 700;
      text-decoration: none;
    }

    .wylyn-print-confirm-actions {
        display: grid;
        grid-template-columns:
          1fr 1fr;
        gap: 10px;
        margin-top: 16px;
      }

      .wylyn-print-confirm-actions button {
        min-height: 48px;
        border-radius: 13px;
      }

      body.wylyn-print-modal-open {
        overflow: hidden;
      }
    `;

    document.head.appendChild(style);
  }
})();


// ============================================================================
// WYLYN3D_ACTIVE_QUEUE_CARD_V1
// Reconstruction depuis la file Bambuddy après rechargement du mobile.
// ============================================================================
(() => {
  if (
    window.__wylynActiveQueueCardV1
  ) {
    return;
  }

  window.__wylynActiveQueueCardV1 =
    true;

  const CARD_ID =
    "wylyn3dActiveQueueCardV1";

  const LOCAL_KEY =
    "wylyn3d.queueContextV5";

  const HANDOFF_KEY =
    "wylyn3d.lastAutoHandoffQueueIdV1";

  let busy = false;


  function escapeHtml(value) {
    return String(
      value ?? ""
    )
      .replaceAll("&", "&amp;")
      .replaceAll("<", "&lt;")
      .replaceAll(">", "&gt;")
      .replaceAll('"', "&quot;")
      .replaceAll("'", "&#039;");
  }


  function readLocalContext() {
    try {
      const raw =
        localStorage.getItem(
          LOCAL_KEY
        );

      return raw
        ? JSON.parse(raw)
        : {};
    }
    catch {
      return {};
    }
  }


  function findHost() {
    // WYLYN3D_BAMBU_STUDIO_HANDOFF_UI_V1
    // La tâche active appartient à la vraie file d'impression.
    const queueList =
      document.getElementById("queueList");

    if (queueList?.parentElement) {
      return {
        parent: queueList.parentElement,
        before: queueList,
      };
    }

    const headings =
      Array.from(
        document.querySelectorAll(
          "h1,h2,h3,h4"
        )
      );

    const recentHeading =
      headings.find(
        (element) =>
          String(
            element.textContent || ""
          )
            .trim()
            .toLowerCase()
            .includes(
              "imports récents"
            )
      );

    if (recentHeading) {
      let container =
        recentHeading.parentElement;

      for (
        let depth = 0;
        container &&
        depth < 3;
        depth += 1
      ) {
        if (
          container.querySelector(
            "button"
          )
        ) {
          return {
            parent:
              container.parentElement,
            before:
              container,
          };
        }

        container =
          container.parentElement;
      }
    }

    const main =
      document.querySelector("main");

    if (main) {
      return {
        parent: main,
        before: null,
      };
    }

    return {
      parent: document.body,
      before: null,
    };
  }


  function ensureCard() {
    let card =
      document.getElementById(
        CARD_ID
      );

    if (card) {
      return card;
    }

    card =
      document.createElement("section");

    card.id = CARD_ID;

    card.style.cssText = [
      "display:none",
      "margin:18px 0",
      "width:100%",
      "max-width:none",
      "min-width:0",
      "box-sizing:border-box",
      "grid-column:1 / -1",
      "justify-self:stretch",
      "padding:18px",
      "border:1px solid rgba(90,210,135,.45)",
      "border-radius:18px",
      "background:rgba(20,28,34,.94)",
      "color:inherit",
    ].join(";");

    const host =
      findHost();

    if (
      host.parent &&
      host.before
    ) {
      host.parent.insertBefore(
        card,
        host.before
      );
    }
    else if (host.parent) {
      host.parent.appendChild(
        card
      );
    }

    return card;
  }


  async function responseJson(
    response
  ) {
    try {
      return await response.json();
    }
    catch {
      return {};
    }
  }


  async function markPlateClear(
    printerId
  ) {
    if (!window.w3RequireMatchingPrinter?.(printerId, 'libération du plateau')) return;
    const confirmed =
      window.confirm(
        (
          "Confirme que la pièce / le travail " +
          "précédent a bien été retiré du plateau " +
          "et que la surface d’impression est libre.\n\n" +
          "Cette action NE lance aucune impression."
        )
      );

    if (!confirmed) {
      return;
    }

    const response =
      await fetch(
        (
          "/api/mobile/printer/" +
          printerId +
          "/clear-plate"
        ),
        {
          method: "POST",
          headers: {
            "Accept":
              "application/json",
          },
        }
      );

    const body =
      await responseJson(
        response
      );

    if (!response.ok) {
      alert(
        body?.detail ||
        "Impossible de marquer le plateau libre."
      );

      return;
    }

    await refresh();
  }


  async function openRecoveredTask(
    queue
  ) {
    if (!window.w3RequireBridgePrinter?.('reprise du prévol')) return;
    if (!window.w3RequireMatchingPrinter?.(queue?.printer_id, 'reprise du prévol')) return;
    const local =
      readLocalContext();

    const resumeContext = {
      ...local,
      queue_item_id:
        Number(queue?.id) || null,
      library_file_id:
        Number(
          queue?.library_file_id
        ) || null,
      printer_id:
        Number(
          queue?.printer_id
        ) || 0,
      plate_id:
        Number(
          queue?.plate_id
        ) || null,
      ams_mapping:
        Array.isArray(
          queue?.ams_mapping
        )
          ? queue.ams_mapping
          : [],
      state: "queued",
    };

    if (
      typeof
      window.__wylyn3dResumeQueueV6
      === "function"
    ) {
      await window
        .__wylyn3dResumeQueueV6(
          resumeContext
        );

      return;
    }

    alert(
      "La modale V6 n'est pas disponible. Recharge la page."
    );
  }


  function autoHandoffToPrint(
    queue,
    card
  ) {
    const queueId =
      Number(queue?.id);

    if (
      !Number.isInteger(queueId) ||
      queueId <= 0
    ) {
      return;
    }

    let previousId = "";

    try {
      previousId =
        localStorage.getItem(
          HANDOFF_KEY
        ) || "";
    }
    catch {
    }

    if (
      previousId ===
      String(queueId)
    ) {
      return;
    }

    try {
      localStorage.setItem(
        HANDOFF_KEY,
        String(queueId)
      );
    }
    catch {
    }

    const printTab =
      document.querySelector(
        '[data-wylyn-open-tab="prints"]'
      );

    if (printTab) {
      printTab.click();
    }

    window.setTimeout(
      () => {
        card.scrollIntoView({
          behavior: "smooth",
          block: "start",
        });

        card.classList.add(
          "wylyn3d-handoff-focus-v1"
        );

        window.setTimeout(
          () => card.classList.remove(
            "wylyn3d-handoff-focus-v1"
          ),
          2600
        );
      },
      180
    );
  }


  function render(data) {
    const card =
      ensureCard();

    if (
      !data ||
      data.active !== true ||
      !data.queue
    ) {
      card.style.display =
        "none";

      return;
    }

    const queue =
      data.queue;

    autoHandoffToPrint(
      queue,
      card
    );

    const printer =
      data.printer || {};

    const plateId =
      Number(queue.plate_id);

    const mapping =
      Array.isArray(
        queue.ams_mapping
      )
        ? queue.ams_mapping
        : [];

    const amsLabel =
      mapping.length
        ? mapping
            .map(
              (value) => {
                const numeric = Number(value);
                return (numeric === 254 || numeric === 255)
                  ? "Porte-bobine extérieur"
                  : "AMS " + (numeric + 1);
              }
            )
            .join(" / ")
        : "non défini";

    const filename =
      queue.filename ||
      (
        "Fichier #" +
        (
          queue.library_file_id ||
          "?"
        )
      );

    const waiting =
      printer
        .awaiting_plate_clear
        === true;

    const safeManual =
      queue.manual_start
        === true;

    card.style.display =
      "block";

    card.innerHTML = `
      <div
        style="
          display:flex;
          gap:12px;
          align-items:flex-start;
          justify-content:space-between;
          flex-wrap:wrap;
        "
      >
        <div>
          <div
            style="
              font-size:.78em;
              letter-spacing:.08em;
              text-transform:uppercase;
              color:#20d677;
              font-weight:700;
              margin-bottom:6px;
            "
          >
            Tâche retrouvée dans Bambuddy
          </div>

          <div
            style="
              font-size:1.28em;
              font-weight:750;
              word-break:break-word;
            "
          >
            ${escapeHtml(filename)}
          </div>
        </div>

        <div
          style="
            padding:7px 11px;
            border-radius:999px;
            border:1px solid ${
              waiting
                ? "rgba(245,190,70,.65)"
                : "rgba(90,210,135,.55)"
            };
          "
        >
          ${
            waiting
              ? "Plateau à libérer"
              : "En attente"
          }
        </div>
      </div>

      <div
        style="
          display:grid;
          grid-template-columns:auto 1fr;
          gap:6px 12px;
          margin:16px 0;
          font-size:.94em;
        "
      >
        <strong>File</strong>
        <span>#${escapeHtml(queue.id)}</span>

        <strong>Plateau modèle</strong>
        <span>${
          plateId > 0
            ? "n°" +
              escapeHtml(plateId)
            : "indéterminé"
        }</span>

        <strong>Plateau requis</strong>
        <span>
          ${escapeHtml(
            queue.bed_type ||
            "inconnu"
          )}
        </span>

        <strong>Bobine</strong>
        <span>${escapeHtml(amsLabel)}</span>

        <strong>Sécurité</strong>
        <span>
          ${
            safeManual
              ? "✅ démarrage manuel"
              : "❌ tâche déjà libérée"
          }
          ·
          ${
            queue
              .skip_filament_check
              === false
              ? "✅ contrôle filament actif"
              : "❌ contrôle filament à vérifier"
          }
        </span>
      </div>

      <div
        style="
          display:grid;
          gap:10px;
        "
      >
        ${
          waiting
            ? `
              <button
                type="button"
                data-wylyn-clear-plate-v1
                style="
                  width:100%;
                  min-height:48px;
                "
              >
                J’ai retiré la pièce — plateau libre
              </button>
            `
            : ""
        }

        <button
          type="button"
          data-wylyn-resume-preflight-v1
          style="
            width:100%;
            min-height:48px;
          "
        >
          Vérifier et imprimer
        </button>
      </div>

      <div
        style="
          opacity:.72;
          margin-top:10px;
          font-size:.84em;
          line-height:1.4;
        "
      >
        Cette carte est reconstruite depuis la file réelle
        de Bambuddy. Il n’est plus nécessaire de retrancher
        le modèle après avoir fermé Wylyn3D.
      </div>
    `;

    card
      .querySelector(
        "[data-wylyn-resume-preflight-v1]"
      )
      ?.addEventListener(
        "click",
        () =>
          openRecoveredTask(
            queue
          )
      );

    card
      .querySelector(
        "[data-wylyn-clear-plate-v1]"
      )
      ?.addEventListener(
        "click",
        () =>
          markPlateClear(
            Number(
              queue.printer_id
            ) || 0
          )
      );
  }


  async function refresh() {
    if (busy) {
      return;
    }

    busy = true;

    try {
      const response =
        await fetch(
          "/api/mobile/queue/active?printer_id=" + Number(window.w3SelectedPrinterId?.() || 0),
          {
            method: "GET",
            cache: "no-store",
            headers: {
              "Accept":
                "application/json",
            },
          }
        );

      if (!response.ok) {
        return;
      }

      render(
        await responseJson(
          response
        )
      );
    }
    catch {
    }
    finally {
      busy = false;
    }
  }


  function initialise() {
    refresh();

    window.setInterval(
      refresh,
      5000
    );
  }


  if (
    document.readyState ===
    "loading"
  ) {
    document.addEventListener(
      "DOMContentLoaded",
      initialise
    );
  }
  else {
    initialise();
  }
})();

// WYLYN3D_PRINTER_EMERGENCY_UI_V1
(function () {
  "use strict";

  const PRINTER_ID = () => Number(window.w3SelectedPrinterId?.() || 0);
  const POLL_MS = 1500;

  let panel = null;
  let phaseNode = null;
  let pauseButton = null;
  let resumeButton = null;
  let stopButton = null;
  let pollTimer = null;
  let commandBusy = false;

  function text(value) {
    return String(value ?? "");
  }

  async function api(path, options = {}) {
    const response = await fetch(path, {
      cache: "no-store",
      headers: {
        "Accept": "application/json",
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
      const message =
        body?.detail ||
        body?.message ||
        ("HTTP " + response.status);

      throw new Error(
        typeof message === "string"
          ? message
          : JSON.stringify(message)
      );
    }

    return body;
  }

  // WYLYN3D_PRINTER_STAGE_SYNC_V2
  let displayedPhaseV2 = "";
  let candidatePhaseV2 = "";
  let candidatePhaseSinceV2 = 0;
  let startupTerminalMismatchSinceV2 = 0;


  function printerRawStateV2(state) {
    return text(
      state?.state ||
      state?.gcode_state
    )
      .trim()
      .toUpperCase();
  }


  function stablePhaseV2(
    desired,
    immediate = false
  ) {
    const value =
      text(desired).trim() ||
      "État imprimante inconnu";

    const now = Date.now();

    if (
      immediate ||
      !displayedPhaseV2
    ) {
      displayedPhaseV2 = value;
      candidatePhaseV2 = value;
      candidatePhaseSinceV2 = now;
      return displayedPhaseV2;
    }

    if (
      value === displayedPhaseV2
    ) {
      candidatePhaseV2 = value;
      candidatePhaseSinceV2 = now;
      return displayedPhaseV2;
    }

    if (
      value !== candidatePhaseV2
    ) {
      candidatePhaseV2 = value;
      candidatePhaseSinceV2 = now;
      return displayedPhaseV2;
    }

    if (
      now - candidatePhaseSinceV2 >= 1000
    ) {
      displayedPhaseV2 = value;
    }

    return displayedPhaseV2;
  }


  function phaseLabel(
    state,
    context = {}
  ) {
    const raw =
      printerRawStateV2(state);

    const stage =
      text(
        state?.stg_cur_name
      ).trim();

    const map = {
      PREPARE:
        "Préparation / calibration",
      SLICING:
        "Préparation du fichier",
      RUNNING:
        "Impression en cours",
      PRINTING:
        "Impression en cours",
      PAUSE:
        "Impression en pause",
      PAUSED:
        "Impression en pause",
      FINISH:
        "Fin d’impression",
      FAILED:
        "Impression arrêtée / échouée",
      IDLE:
        "Imprimante au repos",
    };

    if (
      context.startupTerminalMismatch === true
    ) {
      return stablePhaseV2(
        "Démarrage de l’impression…",
        true
      );
    }

    if (
      raw === "PAUSE" ||
      raw === "PAUSED" ||
      raw === "FAILED" ||
      raw === "FINISH" ||
      raw === "IDLE"
    ) {
      return stablePhaseV2(
        map[raw] || raw,
        true
      );
    }

    if (
      raw === "PREPARE" ||
      raw === "SLICING" ||
      raw === "RUNNING" ||
      raw === "PRINTING"
    ) {
      return stablePhaseV2(
        stage || map[raw]
      );
    }

    return stablePhaseV2(
      stage ||
      map[raw] ||
      raw ||
      "État imprimante inconnu"
    );
  }

  function isPaused(state) {
    const raw =
      text(
        state?.state ||
        state?.gcode_state
      )
        .trim()
        .toUpperCase();

    return (
      raw === "PAUSE" ||
      raw === "PAUSED"
    );
  }

  function isActiveState(state) {
    const raw =
      printerRawStateV2(state);

    return [
      "PREPARE",
      "SLICING",
      "RUNNING",
      "PRINTING",
      "PAUSE",
      "PAUSED",
    ].includes(raw);
  }

  function ensurePanel() {
    if (panel) {
      return;
    }

    const style =
      document.createElement("style");

    style.textContent = `
      #wylyn3dEmergencyControlsV1 {
        position: fixed;
        left: 12px;
        right: 12px;
        bottom: 14px;
        z-index: 2147483646;
        display: none;
        flex-wrap: wrap;
        gap: 10px;
        align-items: stretch;
        padding: 12px;
        border: 1px solid rgba(255,255,255,.18);
        border-radius: 18px;
        background: rgba(15,20,24,.96);
        box-shadow: 0 12px 42px rgba(0,0,0,.48);
        backdrop-filter: blur(10px);
        color: #fff;
        font-family: inherit;
      }

      #wylyn3dEmergencyControlsV1
      .wylyn-emergency-status {
        flex: 1 1 100%;
        min-width: 0;
        padding: 3px 4px 5px;
        font-size: 15px;
        line-height: 1.25;
      }

      #wylyn3dEmergencyControlsV1
      .wylyn-emergency-status strong {
        display: block;
        margin-bottom: 3px;
      }

      #wylyn3dEmergencyControlsV1
      .wylyn-emergency-buttons {
        display: flex;
        gap: 8px;
        width: 100%;
      }

      #wylyn3dEmergencyControlsV1 button {
        flex: 1 1 0;
        min-height: 48px;
        border: 0;
        border-radius: 14px;
        font: inherit;
        font-weight: 800;
        cursor: pointer;
      }

      #wylyn3dEmergencyControlsV1
      .wylyn-pause {
        background: #f4b942;
        color: #161616;
      }

      #wylyn3dEmergencyControlsV1
      .wylyn-resume {
        background: #19cf67;
        color: #07150c;
      }

      #wylyn3dEmergencyControlsV1
      .wylyn-stop {
        background: #e53935;
        color: #fff;
      }

      #wylyn3dEmergencyControlsV1
      button:disabled {
        opacity: .45;
        cursor: default;
      }

      @media (min-width: 720px) {
        #wylyn3dEmergencyControlsV1 {
          left: auto;
          width: 520px;
        }
      }
    `;

    document.head.appendChild(style);

    panel = document.createElement("div");
    panel.id = "wylyn3dEmergencyControlsV1";

    panel.innerHTML = `
      <div class="wylyn-emergency-status">
        <strong>Contrôles imprimante</strong>
        <span data-role="phase">
          Lecture de l’état…
        </span>
      </div>

      <div class="wylyn-emergency-buttons">
        <button
          type="button"
          class="wylyn-pause"
          data-action="pause"
        >
          ⏸ Pause
        </button>

        <button
          type="button"
          class="wylyn-resume"
          data-action="resume"
          style="display:none"
        >
          ▶ Reprendre
        </button>

        <button
          type="button"
          class="wylyn-stop"
          data-action="stop"
        >
          ⏹ STOP
        </button>
      </div>
    `;

    document.body.appendChild(panel);

    phaseNode =
      panel.querySelector(
        '[data-role="phase"]'
      );

    pauseButton =
      panel.querySelector(
        '[data-action="pause"]'
      );

    resumeButton =
      panel.querySelector(
        '[data-action="resume"]'
      );

    stopButton =
      panel.querySelector(
        '[data-action="stop"]'
      );

    pauseButton.addEventListener(
      "click",
      () => command("pause")
    );

    resumeButton.addEventListener(
      "click",
      () => command("resume")
    );

    stopButton.addEventListener(
      "click",
      () => command("stop")
    );
  }

  function setBusy(value) {
    commandBusy = value;

    for (const button of [
      pauseButton,
      resumeButton,
      stopButton,
    ]) {
      if (button) {
        button.disabled = value;
      }
    }
  }

  async function command(action) {
    if (commandBusy) {
      return;
    }

    if (action === "stop") {
      const confirmed = window.confirm(
        "ARRÊTER l’impression en cours ?\n\n"
        + "Cette action annule le travail sur "
        + "l’imprimante et ne peut pas être annulée."
      );

      if (!confirmed) {
        return;
      }
    }
    else if (action === "pause") {
      const confirmed = window.confirm(
        "Mettre l’impression en pause ?"
      );

      if (!confirmed) {
        return;
      }
    }

    if (!window.w3RequireMatchingPrinter?.(PRINTER_ID(), action)) return;
    setBusy(true);

    try {
      await api(
        (
          "/api/mobile/printer/"
          + PRINTER_ID()
          + "/"
          + action
        ),
        {
          method: "POST",
        }
      );

      if (phaseNode) {
        phaseNode.textContent =
          action === "stop"
            ? "Commande STOP envoyée."
            : action === "pause"
              ? "Commande Pause envoyée."
              : "Commande Reprendre envoyée.";
      }

      window.setTimeout(
        poll,
        500,
      );
    }
    catch (error) {
      window.alert(
        "Commande imprimante refusée : "
        + (
          error?.message ||
          String(error)
        )
      );
    }
    finally {
      setBusy(false);
    }
  }

  async function poll() {
    ensurePanel();

    try {
      const [
        stateResult,
        queueResult,
      ] = await Promise.allSettled([
        api(
          (
            "/api/mobile/printer/"
            + PRINTER_ID()
            + "/control-state"
          )
        ),
        api(
          (
            "/api/mobile/queue/active"
            + "?printer_id="
            + PRINTER_ID()
          )
        ),
      ]);

      const state =
        stateResult.status === "fulfilled"
          ? stateResult.value
          : {};

      const activeQueue =
        queueResult.status === "fulfilled"
          ? queueResult.value
          : {};

      const queue =
        activeQueue?.queue || {};

      const queueStatus =
        text(
          queue?.status ||
          queue?.state
        )
          .trim()
          .toLowerCase();

      const queuePrinting =
        activeQueue?.active === true
        &&
        [
          "printing",
          "running",
          "pause",
          "paused",
        ].includes(queueStatus);

      const rawState =
        printerRawStateV2(state);

      const rawActive =
        isActiveState(state);

      const staleTerminalAtStart =
        (
          rawState === "FAILED" ||
          rawState === "FINISH" ||
          rawState === "IDLE" ||
          rawState === ""
        );

      if (
        queuePrinting &&
        !rawActive &&
        staleTerminalAtStart
      ) {
        if (
          !startupTerminalMismatchSinceV2
        ) {
          startupTerminalMismatchSinceV2 =
            Date.now();
        }
      }
      else {
        startupTerminalMismatchSinceV2 =
          0;
      }

      const startupTerminalMismatch =
        Boolean(
          startupTerminalMismatchSinceV2
        )
        &&
        (
          Date.now() -
          startupTerminalMismatchSinceV2
          < 5000
        );

      const active =
        rawActive ||
        queuePrinting;

      panel.style.display =
        active
          ? "flex"
          : "none";

      if (!active) {
        return;
      }

      const phase =
        phaseLabel(
          state,
          {
            queuePrinting,
            startupTerminalMismatch,
          }
        );

      const progress =
        Number(state?.progress);

      const showProgress =
        [
          "RUNNING",
          "PRINTING",
          "PAUSE",
          "PAUSED",
        ].includes(rawState);

      const progressText =
        (
          showProgress &&
          Number.isFinite(progress)
        )
          ? (
              " — "
              + progress.toFixed(0)
              + " %"
            )
          : "";

      // WYLYN3D_PRINTER_ETA_UI_V1
      const remainingMinutes =
        Number(state?.remaining_time);

      let remainingText = "";

      if (
        Number.isFinite(remainingMinutes)
        && remainingMinutes >= 0
      ) {
        const minutes =
          Math.max(
            0,
            Math.round(remainingMinutes)
          );

        const duration =
          minutes >= 60
            ? (
                Math.floor(minutes / 60)
                + " h "
                + String(
                    minutes % 60
                  ).padStart(2, "0")
              )
            : (
                minutes
                + " min"
              );

        const eta =
          new Date(
            Date.now()
            + minutes * 60000
          ).toLocaleTimeString(
            [],
            {
              hour: "2-digit",
              minute: "2-digit",
            }
          );

        remainingText =
          " · "
          + duration
          + " · fin "
          + eta;
      }

      phaseNode.textContent =
        phase
        + progressText
        + remainingText;

      const paused =
        isPaused(state)
        ||
        [
          "pause",
          "paused",
        ].includes(queueStatus);

      pauseButton.style.display =
        paused
          ? "none"
          : "";

      resumeButton.style.display =
        paused
          ? ""
          : "none";
    }
    catch (_) {
      // Ne jamais casser le reste de Wylyn3D.
    }
  }

  function start() {
    ensurePanel();
    poll();

    if (pollTimer) {
      window.clearInterval(
        pollTimer
      );
    }

    pollTimer =
      window.setInterval(
        poll,
        POLL_MS,
      );
  }

  if (
    document.readyState === "loading"
  ) {
    document.addEventListener(
      "DOMContentLoaded",
      start,
      {
        once: true,
      }
    );
  }
  else {
    start();
  }
})();

// WYLYN3D_PRINTER_EMERGENCY_UI_V2
(function () {
  "use strict";

  const PANEL_ID = "wylyn3dEmergencyControlsV1";
  const CLOSE_ID = "wylyn3dEmergencyCloseV2";
  const MINI_ID = "wylyn3dEmergencyMiniV2";
  const COLLAPSED_CLASS = "wylyn-emergency-user-collapsed-v2";

  let collapsed = false;
  let panel = null;
  let mini = null;
  let observer = null;
  let syncTimer = null;

  function panelIsActive() {
    if (!panel) {
      return false;
    }

    return (
      panel.style.display !== "" &&
      panel.style.display !== "none"
    );
  }

  function sync() {
    if (!panel || !mini) {
      return;
    }

    const active = panelIsActive();

    if (!active) {
      collapsed = false;
      panel.classList.remove(COLLAPSED_CLASS);
      mini.style.display = "none";
      return;
    }

    panel.classList.toggle(
      COLLAPSED_CLASS,
      collapsed
    );

    mini.style.display =
      collapsed ? "inline-flex" : "none";
  }

  function collapsePanel() {
    // UI ONLY: no fetch(), no pause, no stop.
    collapsed = true;
    sync();
  }

  function expandPanel() {
    // UI ONLY: restores the existing controls.
    collapsed = false;
    sync();
  }

  function install() {
    panel = document.getElementById(PANEL_ID);

    if (!panel) {
      return false;
    }

    if (document.getElementById(CLOSE_ID)) {
      return true;
    }

    const style = document.createElement("style");
    style.id = "wylyn3dEmergencyUxStyleV2";
    style.textContent = `
      #${PANEL_ID} {
        bottom:
          max(
            14px,
            calc(
              env(safe-area-inset-bottom, 0px)
              + 10px
            )
          );
      }

      #${PANEL_ID}.${COLLAPSED_CLASS} {
        display: none !important;
      }

      #${PANEL_ID} .wylyn-emergency-status {
        position: relative;
        padding-right: 48px;
      }

      #${PANEL_ID} button#${CLOSE_ID} {
        position: absolute;
        top: 4px;
        right: 2px;
        display: inline-flex;
        align-items: center;
        justify-content: center;
        flex: 0 0 40px;
        width: 40px;
        height: 40px;
        min-height: 40px;
        padding: 0;
        border: 0;
        border-radius: 999px;
        background: #e53935;
        color: #fff;
        font-size: 24px;
        font-weight: 900;
        line-height: 1;
        box-shadow: 0 3px 12px rgba(0,0,0,.32);
        cursor: pointer;
        touch-action: manipulation;
      }

      #${PANEL_ID} button#${CLOSE_ID}:active {
        transform: scale(.94);
      }

      #${MINI_ID} {
        position: fixed;
        right: 12px;
        bottom:
          max(
            14px,
            calc(
              env(safe-area-inset-bottom, 0px)
              + 10px
            )
          );
        z-index: 2147483646;
        display: none;
        align-items: center;
        justify-content: center;
        width: 48px;
        height: 48px;
        padding: 0;
        border: 1px solid rgba(255,255,255,.2);
        border-radius: 999px;
        background: rgba(15,20,24,.96);
        color: #fff;
        box-shadow: 0 8px 24px rgba(0,0,0,.42);
        font: inherit;
        font-size: 23px;
        cursor: pointer;
        touch-action: manipulation;
      }

      #${MINI_ID}:active {
        transform: scale(.94);
      }

      @media (max-width: 719px) {
        #${PANEL_ID} {
          left: 10px;
          right: 10px;
          width: auto;
          max-height:
            calc(
              100dvh
              - env(safe-area-inset-top, 0px)
              - env(safe-area-inset-bottom, 0px)
              - 24px
            );
          overflow: auto;
        }
      }
    `;
    document.head.appendChild(style);

    const status =
      panel.querySelector(
        ".wylyn-emergency-status"
      );

    if (!status) {
      return false;
    }

    const close = document.createElement("button");
    close.id = CLOSE_ID;
    close.type = "button";
    close.setAttribute(
      "aria-label",
      "Réduire les contrôles imprimante"
    );
    close.title =
      "Réduire les contrôles — l’impression continue";
    close.textContent = "×";

    close.addEventListener(
      "click",
      (event) => {
        event.preventDefault();
        event.stopPropagation();
        collapsePanel();
      }
    );

    status.appendChild(close);

    mini = document.createElement("button");
    mini.id = MINI_ID;
    mini.type = "button";
    mini.setAttribute(
      "aria-label",
      "Rouvrir les contrôles imprimante"
    );
    mini.title =
      "Rouvrir les contrôles imprimante";
    mini.textContent = "🖨️";

    mini.addEventListener(
      "click",
      (event) => {
        event.preventDefault();
        event.stopPropagation();
        expandPanel();
      }
    );

    document.body.appendChild(mini);

    observer = new MutationObserver(sync);
    observer.observe(
      panel,
      {
        attributes: true,
        attributeFilter: [
          "style",
          "class",
        ],
      }
    );

    syncTimer = window.setInterval(
      sync,
      1000
    );

    window.addEventListener(
      "pagehide",
      () => {
        observer?.disconnect();
        observer = null;

        if (syncTimer) {
          window.clearInterval(syncTimer);
          syncTimer = null;
        }
      },
      { once: true }
    );

    sync();
    return true;
  }

  function initialise() {
    if (install()) {
      return;
    }

    const bodyObserver =
      new MutationObserver(() => {
        if (install()) {
          bodyObserver.disconnect();
        }
      });

    bodyObserver.observe(
      document.body,
      {
        childList: true,
        subtree: true,
      }
    );

    window.setTimeout(
      () => bodyObserver.disconnect(),
      15000
    );
  }

  if (
    document.readyState ===
    "loading"
  ) {
    document.addEventListener(
      "DOMContentLoaded",
      initialise,
      { once: true }
    );
  }
  else {
    initialise();
  }
})();

// WYLYN3D_MOBILE_NEXT_ACTION_DOCK_V1
(function () {
  "use strict";

  const DOCK_ID =
    "wylyn3dMobileNextActionDockV1";

  const ACTION_ID =
    "wylyn3dMobileNextActionButtonV1";

  let dock = null;
  let actionButton = null;
  let currentTarget = null;
  let rafPending = false;

  const ACTIONS = [
    {
      selector:
        "[data-wylyn-clear-plate-v1]",
      label:
        "J’ai retiré la pièce — plateau libre",
      eyebrow:
        "Prochaine étape",
    },
    {
      selector:
        "[data-wylyn-resume-preflight-v1]",
      label:
        "Vérifier avant impression",
      eyebrow:
        "Tâche prête dans Bambuddy",
    },
    {
      selector:
        "[data-wylyn-print-now-v5]",
      label:
        "Vérifier et imprimer",
      eyebrow:
        "Fichier prêt",
    },
  ];

  function isRendered(element) {
    if (
      !element ||
      !element.isConnected ||
      element.disabled
    ) {
      return false;
    }

    const style =
      window.getComputedStyle(element);

    if (
      style.display === "none" ||
      style.visibility === "hidden"
    ) {
      return false;
    }

    return (
      element.getClientRects().length > 0
    );
  }

  function isInViewport(element) {
    if (!isRendered(element)) {
      return false;
    }

    const rect =
      element.getBoundingClientRect();

    const viewportHeight =
      window.innerHeight ||
      document.documentElement.clientHeight;

    /*
     * Consider the real button "available on screen"
     * when most of its height is visible. In that case
     * there is no reason to duplicate it in the dock.
     */
    const margin = 12;

    return (
      rect.bottom >= margin &&
      rect.top <=
        viewportHeight - margin
    );
  }

  function printerControlsVisible() {
    const panel =
      document.getElementById(
        "wylyn3dEmergencyControlsV1"
      );

    if (!panel) {
      return false;
    }

    const style =
      window.getComputedStyle(panel);

    return (
      style.display !== "none" &&
      panel.getClientRects().length > 0
    );
  }

  function preflightOpen() {
    const overlay =
      document.querySelector(
        ".wylyn-print-confirm-overlay"
      );

    return Boolean(
      overlay &&
      overlay.hidden !== true &&
      window.getComputedStyle(overlay)
        .display !== "none"
    );
  }

  function findAction() {
    for (const action of ACTIONS) {
      const elements =
        Array.from(
          document.querySelectorAll(
            action.selector
          )
        );

      for (const element of elements) {
        if (isRendered(element)) {
          return {
            ...action,
            element,
          };
        }
      }
    }

    return null;
  }

  function ensureDock() {
    if (dock) {
      return;
    }

    const style =
      document.createElement("style");

    style.id =
      "wylyn3dMobileNextActionDockStyleV1";

    style.textContent = `
      #${DOCK_ID} {
        position: fixed;
        left: 10px;
        right: 10px;
        bottom:
          max(
            10px,
            calc(
              env(safe-area-inset-bottom, 0px)
              + 8px
            )
          );

        z-index: 9000;

        display: none;
        grid-template-columns: 1fr;
        gap: 4px;

        width: auto;
        max-width: 520px;
        margin: 0 auto;
        padding: 8px;

        border: 1px solid
          rgba(85, 213, 138, .55);
        border-radius: 17px;

        background:
          rgba(15, 22, 29, .97);

        box-shadow:
          0 10px 34px
          rgba(0, 0, 0, .46);

        backdrop-filter: blur(10px);
        color: #f4f7fb;

        font-family: inherit;
      }

      #${DOCK_ID}
      .wylyn-next-action-eyebrow-v1 {
        padding: 0 5px;
        color: #9fb0c4;
        font-size: 11px;
        font-weight: 750;
        letter-spacing: .07em;
        line-height: 1.2;
        text-transform: uppercase;
      }

      #${ACTION_ID} {
        width: 100%;
        min-height: 50px;
        margin: 0;
        padding: 10px 14px;

        border: 1px solid
          rgba(85, 213, 138, .85);
        border-radius: 13px;

        background:
          rgba(85, 213, 138, .15);
        color: inherit;

        font: inherit;
        font-weight: 800;
        line-height: 1.25;

        cursor: pointer;
        touch-action: manipulation;
      }

      #${ACTION_ID}:active {
        transform: scale(.985);
      }

      @media (min-width: 720px) {
        #${DOCK_ID} {
          display: none !important;
        }
      }
    `;

    document.head.appendChild(style);

    dock =
      document.createElement("aside");

    dock.id = DOCK_ID;
    dock.setAttribute(
      "aria-live",
      "polite"
    );

    dock.innerHTML = `
      <div
        class="wylyn-next-action-eyebrow-v1"
        data-role="eyebrow"
      >
        Prochaine étape
      </div>

      <button
        id="${ACTION_ID}"
        type="button"
      >
        Continuer
      </button>
    `;

    document.body.appendChild(dock);

    actionButton =
      document.getElementById(
        ACTION_ID
      );

    actionButton.addEventListener(
      "click",
      (event) => {
        event.preventDefault();
        event.stopPropagation();

        const target =
          currentTarget?.element;

        if (!isRendered(target)) {
          scheduleSync();
          return;
        }

        /*
         * IMPORTANT:
         * This dock owns ZERO printer workflow.
         * It delegates to the existing real button.
         *
         * - print-now-v5 -> existing V6 preflight
         * - resume-preflight -> existing V6 preflight
         * - clear-plate -> existing confirmation + endpoint
         */
        target.click();

        window.setTimeout(
          scheduleSync,
          80
        );
      }
    );
  }

  function sync() {
    rafPending = false;
    ensureDock();

    /*
     * Never compete visually with:
     * - the V6 preflight modal
     * - the emergency print controls
     */
    if (
      preflightOpen() ||
      printerControlsVisible()
    ) {
      currentTarget = null;
      dock.style.display = "none";
      return;
    }

    const found = findAction();

    if (
      !found ||
      isInViewport(found.element)
    ) {
      currentTarget = found;
      dock.style.display = "none";
      return;
    }

    currentTarget = found;

    const eyebrow =
      dock.querySelector(
        '[data-role="eyebrow"]'
      );

    if (eyebrow) {
      eyebrow.textContent =
        found.eyebrow;
    }

    actionButton.textContent =
      found.label;

    dock.style.display = "grid";
  }

  function scheduleSync() {
    if (rafPending) {
      return;
    }

    rafPending = true;

    window.requestAnimationFrame(sync);
  }

  function initialise() {
    ensureDock();
    scheduleSync();

    /*
     * DOM mutations catch:
     * - a prepared file becoming ready
     * - Bambuddy active queue reconstruction
     * - plate-clear state changing
     */
    const observer =
      new MutationObserver(
        scheduleSync
      );

    observer.observe(
      document.body,
      {
        childList: true,
        subtree: true,
        attributes: true,
        attributeFilter: [
          "hidden",
          "disabled",
          "style",
          "class",
        ],
      }
    );

    window.addEventListener(
      "scroll",
      scheduleSync,
      {
        passive: true,
      }
    );

    window.addEventListener(
      "resize",
      scheduleSync,
      {
        passive: true,
      }
    );

    /*
     * Small fallback for DOM changes performed by code
     * that can be awkward for MutationObserver timing.
     * No network request is made.
     */
    const timer =
      window.setInterval(
        scheduleSync,
        1200
      );

    window.addEventListener(
      "pagehide",
      () => {
        observer.disconnect();
        window.clearInterval(timer);
      },
      {
        once: true,
      }
    );
  }

  if (
    document.readyState ===
    "loading"
  ) {
    document.addEventListener(
      "DOMContentLoaded",
      initialise,
      {
        once: true,
      }
    );
  }
  else {
    initialise();
  }
})();

// WYLYN3D_PRINTER_EMERGENCY_TERMINAL_HIDE_V3
(function () {
  "use strict";

  const PANEL_ID =
    "wylyn3dEmergencyControlsV1";

  const MINI_ID =
    "wylyn3dEmergencyMiniV2";

  const HIDDEN_CLASS =
    "wylyn-emergency-terminal-hidden-v3";

  let panel = null;
  let phase = null;
  let observer = null;
  let timer = null;

  function normalise(value) {
    return String(value || "")
      .trim()
      .toLowerCase()
      .normalize("NFD")
      .replace(
        /[\u0300-\u036f]/g,
        ""
      );
  }

  function terminalPhase() {
    const value =
      normalise(
        phase?.textContent
      );

    /*
     * Terminal printer states.
     *
     * Important: this deliberately ignores a stale current_print
     * value. The V1 panel can otherwise stay visible after FINISH.
     */
    return (
      value.startsWith(
        "fin d’impression"
      ) ||
      value.startsWith(
        "fin d'impression"
      ) ||
      value.startsWith(
        "impression arretee"
      ) ||
      value.startsWith(
        "impression echouee"
      ) ||
      value.includes(
        "arretee / echouee"
      ) ||
      value.startsWith(
        "imprimante au repos"
      ) ||
      value === "finish" ||
      value === "failed" ||
      value === "idle"
    );
  }

  function sync() {
    if (!panel || !phase) {
      return;
    }

    const terminal =
      terminalPhase();

    panel.classList.toggle(
      HIDDEN_CLASS,
      terminal
    );

    const mini =
      document.getElementById(
        MINI_ID
      );

    if (mini) {
      mini.classList.toggle(
        HIDDEN_CLASS,
        terminal
      );

      if (terminal) {
        mini.style.display =
          "none";
      }
    }
  }

  function install() {
    panel =
      document.getElementById(
        PANEL_ID
      );

    if (!panel) {
      return false;
    }

    phase =
      panel.querySelector(
        '[data-role="phase"]'
      );

    if (!phase) {
      return false;
    }

    if (
      !document.getElementById(
        "wylyn3dEmergencyTerminalStyleV3"
      )
    ) {
      const style =
        document.createElement(
          "style"
        );

      style.id =
        "wylyn3dEmergencyTerminalStyleV3";

      style.textContent = `
        #${PANEL_ID}.${HIDDEN_CLASS},
        #${MINI_ID}.${HIDDEN_CLASS} {
          display: none !important;
        }
      `;

      document.head.appendChild(
        style
      );
    }

    observer =
      new MutationObserver(
        sync
      );

    observer.observe(
      phase,
      {
        childList: true,
        subtree: true,
        characterData: true,
      }
    );

    /*
     * V1 also changes panel style during polling.
     * Watch it so a stale display:flex cannot bring FINISH back.
     */
    observer.observe(
      panel,
      {
        attributes: true,
        attributeFilter: [
          "style",
          "class",
        ],
      }
    );

    timer =
      window.setInterval(
        sync,
        700
      );

    window.addEventListener(
      "pagehide",
      () => {
        observer?.disconnect();

        if (timer) {
          window.clearInterval(
            timer
          );
        }
      },
      {
        once: true,
      }
    );

    sync();
    return true;
  }

  function initialise() {
    if (install()) {
      return;
    }

    const bodyObserver =
      new MutationObserver(
        () => {
          if (install()) {
            bodyObserver
              .disconnect();
          }
        }
      );

    bodyObserver.observe(
      document.body,
      {
        childList: true,
        subtree: true,
      }
    );

    window.setTimeout(
      () =>
        bodyObserver.disconnect(),
      15000
    );
  }

  if (
    document.readyState ===
    "loading"
  ) {
    document.addEventListener(
      "DOMContentLoaded",
      initialise,
      {
        once: true,
      }
    );
  }
  else {
    initialise();
  }
})();

// WYLYN3D_CAMERA_LIVE_UI_V1
(function () {
  "use strict";

  const PANEL_ID = "wylyn3dEmergencyControlsV1";
  const BUTTON_ID = "wylyn3dCameraLiveButtonV1";
  const OVERLAY_ID = "wylyn3dCameraLiveOverlayV1";
  const IMAGE_ID = "wylyn3dCameraLiveImageV1";

  let image = null;
  let overlay = null;
  let status = null;

  function streamUrl() {
    return (
      "/api/mobile/printer/" + Number(window.w3SelectedPrinterId?.() || 0) + "/camera/stream"
      + "?fps=5&_="
      + Date.now()
    );
  }

  window.addEventListener('wylyn3d:printerchange', closeViewer);

  function closeViewer() {
    if (image) {
      image.remove();
      image = null;
    }

    if (overlay) {
      overlay.style.display = "none";
    }

    if (status) {
      status.textContent = "";
    }
  }

  function openViewer() {
    const targetId = Number(window.w3SelectedPrinterId?.() || 0);
    if (!window.w3RequireMatchingPrinter?.(targetId, 'caméra')) return;
    ensureOverlay();
    closeViewer();

    overlay.style.display = "flex";
    status.textContent = "Connexion à la caméra…";

    image = document.createElement("img");
    image.id = IMAGE_ID;
    image.alt = "Caméra en direct de l’imprimante";
    image.decoding = "async";

    image.addEventListener(
      "load",
      () => {
        if (status) {
          status.textContent = "Caméra en direct";
        }
      }
    );

    image.addEventListener(
      "error",
      () => {
        if (status) {
          status.textContent =
            "Flux caméra indisponible. Ferme puis réessaie.";
        }
      }
    );

    const mount =
      overlay.querySelector("[data-wylyn-camera-mount]");

    mount.replaceChildren(image);
    image.src = streamUrl();
  }

  function ensureOverlay() {
    if (overlay) {
      return;
    }

    const style = document.createElement("style");
    style.id = "wylyn3dCameraLiveStyleV1";

    style.textContent = `
      #${BUTTON_ID} {
        grid-column: 1 / -1;
        min-height: 46px;
        border: 1px solid rgba(90,190,255,.72);
        border-radius: 13px;
        background: rgba(48,135,190,.18);
        color: #eef8ff;
        font: inherit;
        font-weight: 800;
        cursor: pointer;
        touch-action: manipulation;
      }

      #${BUTTON_ID}:active {
        transform: scale(.985);
      }

      #${OVERLAY_ID} {
        position: fixed;
        inset: 0;
        z-index: 2147483647;
        display: none;
        align-items: center;
        justify-content: center;
        padding:
          max(12px, env(safe-area-inset-top, 0px))
          12px
          max(12px, env(safe-area-inset-bottom, 0px));
        background: rgba(0,0,0,.88);
        backdrop-filter: blur(8px);
      }

      #${OVERLAY_ID} .wylyn-camera-card-v1 {
        position: relative;
        width: min(94vw, 920px);
        max-height: 92dvh;
        padding: 14px;
        border: 1px solid #3b4754;
        border-radius: 18px;
        background: #0f151b;
        color: #f5f8fb;
        box-shadow: 0 18px 50px rgba(0,0,0,.55);
      }

      #${OVERLAY_ID} .wylyn-camera-title-v1 {
        margin: 0 56px 10px 2px;
        font-size: 18px;
        font-weight: 850;
      }

      #${OVERLAY_ID} .wylyn-camera-close-v1 {
        position: absolute;
        top: 9px;
        right: 9px;
        width: 44px;
        height: 44px;
        padding: 0;
        border: 0;
        border-radius: 999px;
        background: #e53935;
        color: #fff;
        font-size: 26px;
        font-weight: 900;
        line-height: 1;
        cursor: pointer;
        touch-action: manipulation;
      }

      #${OVERLAY_ID} [data-wylyn-camera-mount] {
        display: grid;
        place-items: center;
        width: 100%;
        aspect-ratio: 16 / 9;
        overflow: hidden;
        border-radius: 12px;
        background: #000;
      }

      #${IMAGE_ID} {
        display: block;
        width: 100%;
        height: 100%;
        object-fit: contain;
        background: #000;
      }

      #${OVERLAY_ID} .wylyn-camera-status-v1 {
        min-height: 1.4em;
        margin: 9px 2px 0;
        color: #aebdca;
        font-size: 13px;
      }
    `;

    document.head.appendChild(style);

    overlay = document.createElement("div");
    overlay.id = OVERLAY_ID;

    overlay.innerHTML = `
      <section
        class="wylyn-camera-card-v1"
        role="dialog"
        aria-modal="true"
        aria-label="Caméra imprimante"
      >
        <h2 class="wylyn-camera-title-v1">
          📷 Caméra Wylyn3D
        </h2>

        <button
          type="button"
          class="wylyn-camera-close-v1"
          aria-label="Fermer la caméra"
          title="Fermer la caméra"
        >
          ×
        </button>

        <div data-wylyn-camera-mount></div>

        <div
          class="wylyn-camera-status-v1"
          data-wylyn-camera-status
        ></div>
      </section>
    `;

    document.body.appendChild(overlay);

    status =
      overlay.querySelector("[data-wylyn-camera-status]");

    overlay
      .querySelector(".wylyn-camera-close-v1")
      .addEventListener(
        "click",
        (event) => {
          event.preventDefault();
          closeViewer();
        }
      );

    overlay.addEventListener(
      "click",
      (event) => {
        if (event.target === overlay) {
          closeViewer();
        }
      }
    );

    document.addEventListener(
      "keydown",
      (event) => {
        if (
          event.key === "Escape"
          && overlay?.style.display === "flex"
        ) {
          closeViewer();
        }
      }
    );

    document.addEventListener(
      "visibilitychange",
      () => {
        if (document.hidden) {
          closeViewer();
        }
      }
    );

    window.addEventListener("pagehide", closeViewer);
  }

  function installButton() {
    const panel = document.getElementById(PANEL_ID);

    if (!panel) {
      return false;
    }

    if (document.getElementById(BUTTON_ID)) {
      return true;
    }

    const actions =
      panel.querySelector(".wylyn-emergency-actions");

    if (!actions) {
      return false;
    }

    ensureOverlay();

    const button = document.createElement("button");
    button.id = BUTTON_ID;
    button.type = "button";
    button.textContent = "📷 Voir la caméra";

    button.addEventListener(
      "click",
      (event) => {
        event.preventDefault();
        event.stopPropagation();
        openViewer();
      }
    );

    actions.appendChild(button);

    const panelObserver =
      new MutationObserver(
        () => {
          if (
            overlay?.style.display !== "flex"
          ) {
            return;
          }

          const panelStyle =
            window.getComputedStyle(panel);

          if (panelStyle.display === "none") {
            closeViewer();
          }
        }
      );

    panelObserver.observe(
      panel,
      {
        attributes: true,
        attributeFilter: ["style", "class"],
      }
    );

    return true;
  }

  function initialise() {
    if (installButton()) {
      return;
    }

    const observer =
      new MutationObserver(
        () => {
          if (installButton()) {
            observer.disconnect();
          }
        }
      );

    observer.observe(
      document.body,
      {
        childList: true,
        subtree: true,
      }
    );

    window.setTimeout(
      () => observer.disconnect(),
      15000
    );
  }

  if (document.readyState === "loading") {
    document.addEventListener(
      "DOMContentLoaded",
      initialise,
      { once: true }
    );
  }
  else {
    initialise();
  }

  // WYLYN3D_CAMERA_OPENER_V3
  // API interne Wylyn3D indépendante du panneau Pause/STOP.
  window.wylyn3dCameraViewer = {
    open: openViewer,
    close: closeViewer,
  };

})();

// WYLYN3D_CAMERA_ANYTIME_V2
(function () {
  "use strict";

  const QUICK_ID =
    "wylyn3dCameraQuickButtonV2";

  const PRINT_BUTTON_ID =
    "wylyn3dCameraLiveButtonV1";

  const PRINT_PANEL_ID =
    "wylyn3dEmergencyControlsV1";

  const NEXT_DOCK_ID =
    "wylyn3dMobileNextActionDockV1";

  function elementVisible(element) {
    if (!element) {
      return false;
    }

    const style =
      window.getComputedStyle(element);

    return (
      style.display !== "none"
      && style.visibility !== "hidden"
      && element.getClientRects().length > 0
    );
  }

  function printControlsVisible() {
    return elementVisible(
      document.getElementById(
        PRINT_PANEL_ID
      )
    );
  }

  function nextDockVisible() {
    return elementVisible(
      document.getElementById(
        NEXT_DOCK_ID
      )
    );
  }

  function sync() {
    const quick =
      document.getElementById(
        QUICK_ID
      );

    if (!quick) {
      return;
    }

    // Pendant un print, la caméra existe déjà dans le panneau Pause/STOP.
    if (printControlsVisible()) {
      quick.style.display = "none";
      return;
    }

    quick.style.display = "inline-flex";

    // Si le dock "Prochaine étape" est visible, on décale la caméra.
    quick.classList.toggle(
      "wylyn-camera-above-next-v2",
      nextDockVisible()
    );
  }

  function openCamera() {
    const viewer =
      window.wylyn3dCameraViewer;

    if (
      viewer
      && typeof viewer.open === "function"
    ) {
      viewer.open();
      return true;
    }

    // Fallback de compatibilité si un ancien cache mélange les versions.
    const realButton =
      document.getElementById(
        PRINT_BUTTON_ID
      );

    if (!realButton) {
      return false;
    }

    realButton.click();
    return true;
  }


  function install() {
    if (
      document.getElementById(
        QUICK_ID
      )
    ) {
      sync();
      return true;
    }

    const style =
      document.createElement("style");

    style.id =
      "wylyn3dCameraAnytimeStyleV2";

    style.textContent = `
      #${QUICK_ID} {
        position: fixed;
        right: 14px;
        bottom:
          max(
            18px,
            calc(
              env(safe-area-inset-bottom, 0px)
              + 14px
            )
          );

        z-index: 8500;

        display: inline-flex;
        align-items: center;
        justify-content: center;
        gap: 7px;

        min-width: 52px;
        height: 52px;
        padding: 0 15px;

        border: 1px solid
          rgba(90,190,255,.78);
        border-radius: 999px;

        background:
          rgba(17,31,42,.96);
        color: #eef8ff;

        box-shadow:
          0 8px 26px
          rgba(0,0,0,.40);

        font: inherit;
        font-weight: 850;
        line-height: 1;

        cursor: pointer;
        touch-action: manipulation;

        transition:
          bottom .18s ease,
          transform .12s ease;
      }

      #${QUICK_ID}:active {
        transform: scale(.95);
      }

      #${QUICK_ID}
      .wylyn-camera-quick-label-v2 {
        font-size: 14px;
      }

      #${QUICK_ID}
      .wylyn-camera-quick-icon-v2 {
        font-size: 21px;
      }

      #${QUICK_ID}.wylyn-camera-above-next-v2 {
        bottom:
          max(
            92px,
            calc(
              env(safe-area-inset-bottom, 0px)
              + 88px
            )
          );
      }

      @media (max-width: 420px) {
        #${QUICK_ID} {
          width: 52px;
          min-width: 52px;
          padding: 0;
        }

        #${QUICK_ID}
        .wylyn-camera-quick-label-v2 {
          display: none;
        }
      }
    `;

    document.head.appendChild(style);

    const button =
      document.createElement("button");

    button.id = QUICK_ID;
    button.type = "button";
    button.title =
      "Voir la caméra de la P1S";

    button.setAttribute(
      "aria-label",
      "Voir la caméra de la P1S"
    );

    button.innerHTML = `
      <span
        class="wylyn-camera-quick-icon-v2"
        aria-hidden="true"
      >
        📷
      </span>

      <span
        class="wylyn-camera-quick-label-v2"
      >
        Caméra
      </span>
    `;

    button.addEventListener(
      "click",
      (event) => {
        event.preventDefault();
        event.stopPropagation();

        if (!openCamera()) {
          window.setTimeout(
            openCamera,
            250
          );
        }
      }
    );

    document.body.appendChild(button);

    sync();

    const observer =
      new MutationObserver(sync);

    observer.observe(
      document.body,
      {
        childList: true,
        subtree: true,
        attributes: true,
        attributeFilter: [
          "style",
          "class",
        ],
      }
    );

    window.addEventListener(
      "resize",
      sync,
      { passive: true }
    );

    const timer =
      window.setInterval(
        sync,
        1000
      );

    window.addEventListener(
      "pagehide",
      () => {
        observer.disconnect();
        window.clearInterval(timer);
      },
      { once: true }
    );

    return true;
  }

  function initialise() {
    install();
  }

  if (
    document.readyState ===
    "loading"
  ) {
    document.addEventListener(
      "DOMContentLoaded",
      initialise,
      { once: true }
    );
  }
  else {
    initialise();
  }
})();

// WYLYN3D_SAFE_PRINT_SETTINGS_UI_V1
// WYLYN3D_SAFE_PRINT_SETTINGS_UI_FIX_V3
(function () {
  "use strict";

  const STORAGE =
    "wylyn3d.safePrintSettingsV1";

  const BUTTON_ID =
    "wylyn3dPrintSettingsButtonV1";

  const MODAL_ID =
    "wylyn3dPrintSettingsModalV1";

  const EMERGENCY_ID =
    "wylyn3dEmergencyControlsV1";

  const defaults = {
    support: "default",
    infill: "default",
    layer: "default",
    adhesion: "default",
  };

  function load() {
    try {
      const raw = JSON.parse(
        localStorage.getItem(STORAGE) || "{}"
      );

      return {
        ...defaults,
        ...raw,
      };
    }
    catch (_) {
      return { ...defaults };
    }
  }

  function save(value) {
    localStorage.setItem(
      STORAGE,
      JSON.stringify(value)
    );
  }

  function activeCount(value = load()) {
    return Object.values(value)
      .filter((value) => value !== "default")
      .length;
  }

  function processOverrides() {
    const cfg = load();
    const out = {};

    if (cfg.support === "on") {
      out.enable_support = true;
    }
    else if (cfg.support === "off") {
      out.enable_support = false;
    }

    if (cfg.infill !== "default") {
      out.sparse_infill_density =
        Number(cfg.infill);
    }

    if (cfg.layer !== "default") {
      out.layer_height =
        Number(cfg.layer);
    }

    if (cfg.adhesion === "auto") {
      out.brim_type = "auto_brim";
    }
    else if (cfg.adhesion === "off") {
      out.brim_type = "no_brim";
    }

    return out;
  }

  function emergencyVisible() {
    const element =
      document.getElementById(
        EMERGENCY_ID
      );

    if (!element) {
      return false;
    }

    const style =
      window.getComputedStyle(element);

    return (
      style.display !== "none"
      && style.visibility !== "hidden"
      && element.getClientRects().length > 0
    );
  }

  function syncButton() {
    const button =
      document.getElementById(
        BUTTON_ID
      );

    if (!button) {
      return;
    }

    const wantedDisplay =
      emergencyVisible()
        ? "none"
        : "inline-flex";

    if (
      button.style.display
      !== wantedDisplay
    ) {
      button.style.display =
        wantedDisplay;
    }

    const label =
      button.querySelector(
        "[data-wylyn-settings-label]"
      );

    if (!label) {
      return;
    }

    const count =
      activeCount();

    const wantedText =
      count > 0
        ? `Paramètres d’impression · ${count}`
        : "Paramètres d’impression";

    if (
      label.textContent
      !== wantedText
    ) {
      label.textContent =
        wantedText;
    }
  }

  function ensureStyle() {
    if (
      document.getElementById(
        "wylyn3dPrintSettingsStyleV1"
      )
    ) {
      return;
    }

    const style =
      document.createElement("style");

    style.id =
      "wylyn3dPrintSettingsStyleV1";

    style.textContent = `
      #${BUTTON_ID} {
        position: fixed;
        left: 14px;
        bottom:
          max(
            18px,
            calc(
              env(safe-area-inset-bottom, 0px)
              + 14px
            )
          );

        z-index: 8400;

        display: inline-flex;
        align-items: center;
        justify-content: center;
        gap: 7px;

        min-height: 52px;
        padding: 0 15px;

        border: 1px solid rgba(180,190,205,.58);
        border-radius: 999px;

        background: rgba(17,31,42,.96);
        color: #eef8ff;

        box-shadow:
          0 8px 26px rgba(0,0,0,.40);

        font: inherit;
        font-weight: 800;
        cursor: pointer;
        touch-action: manipulation;
      }

      #${BUTTON_ID}:active {
        transform: scale(.96);
      }

      #${MODAL_ID} {
        position: fixed;
        inset: 0;
        z-index: 2147483647;

        display: none;
        align-items: center;
        justify-content: center;

        padding:
          max(12px, env(safe-area-inset-top, 0px))
          12px
          max(12px, env(safe-area-inset-bottom, 0px));

        background: rgba(0,0,0,.86);
        backdrop-filter: blur(8px);
      }

      #${MODAL_ID}
      .wylyn-settings-card-v1 {
        position: relative;
        width: min(94vw, 560px);
        max-height: 92dvh;
        overflow: auto;

        padding: 18px;

        border: 1px solid #3b4754;
        border-radius: 18px;

        background: #0f151b;
        color: #f5f8fb;

        box-shadow:
          0 18px 50px rgba(0,0,0,.55);
      }

      #${MODAL_ID} h2 {
        margin: 0 48px 5px 0;
        font-size: 20px;
      }

      #${MODAL_ID}
      .wylyn-settings-sub-v1 {
        margin: 0 0 16px;
        color: #aebdca;
        font-size: 13px;
        line-height: 1.4;
      }

      #${MODAL_ID}
      .wylyn-settings-close-v1 {
        position: absolute;
        top: 10px;
        right: 10px;

        width: 42px;
        height: 42px;

        border: 0;
        border-radius: 999px;

        background: #394653;
        color: #fff;

        font-size: 24px;
        font-weight: 900;
        cursor: pointer;
      }

      #${MODAL_ID}
      .wylyn-settings-grid-v1 {
        display: grid;
        gap: 13px;
      }

      #${MODAL_ID} label {
        display: grid;
        gap: 6px;

        color: #dce5ec;
        font-size: 14px;
        font-weight: 750;
      }

      #${MODAL_ID} select {
        width: 100%;
        min-height: 45px;
        padding: 0 11px;

        border: 1px solid #465462;
        border-radius: 11px;

        background: #18222b;
        color: #fff;

        font: inherit;
      }

      #${MODAL_ID}
      .wylyn-settings-note-v1 {
        margin-top: 15px;
        padding: 11px 12px;

        border-radius: 11px;
        background: rgba(69,129,165,.12);

        color: #b9c9d5;
        font-size: 12px;
        line-height: 1.45;
      }

      #${MODAL_ID}
      .wylyn-settings-actions-v1 {
        display: grid;
        grid-template-columns: 1fr 1fr;
        gap: 10px;

        margin-top: 16px;
      }

      #${MODAL_ID}
      .wylyn-settings-actions-v1 button {
        min-height: 46px;

        border: 1px solid #465462;
        border-radius: 12px;

        background: #1a2630;
        color: #fff;

        font: inherit;
        font-weight: 800;
        cursor: pointer;
      }

      #${MODAL_ID}
      .wylyn-settings-actions-v1
      [data-wylyn-save] {
        border-color: rgba(67,190,125,.72);
        background: rgba(42,139,87,.28);
      }

      @media (max-width: 420px) {
        #${BUTTON_ID} {
          width: 52px;
          min-width: 52px;
          padding: 0;
          font-size: 21px;
        }

        #${BUTTON_ID}
        [data-wylyn-settings-label] {
          display: none;
        }
      }
    `;

    document.head.appendChild(style);
  }

  function fillForm(
    modal,
    cfg
  ) {
    for (
      const element of
      modal.querySelectorAll(
        "[data-wylyn-setting]"
      )
    ) {
      const key =
        element.dataset.wylynSetting;

      element.value =
        cfg[key]
        ?? defaults[key];
    }
  }

  function ensureModal() {
    let modal =
      document.getElementById(
        MODAL_ID
      );

    if (modal) {
      return modal;
    }

    modal =
      document.createElement("div");

    modal.id = MODAL_ID;

    modal.innerHTML = `
      <section
        class="wylyn-settings-card-v1"
        role="dialog"
        aria-modal="true"
        aria-label="Paramètres d’impression"
      >
        <button
          type="button"
          class="wylyn-settings-close-v1"
          aria-label="Fermer"
        >
          ×
        </button>

        <h2>⚙️ Paramètres d’impression</h2>

        <p class="wylyn-settings-sub-v1">
          Modifications sûres appliquées au
          <strong>prochain Préparer</strong>.
        </p>

        <div class="wylyn-settings-grid-v1">
          <label>
            Supports
            <select data-wylyn-setting="support">
              <option value="default">Par défaut</option>
              <option value="on">Activés</option>
              <option value="off">Désactivés</option>
            </select>
          </label>

          <label>
            Remplissage
            <select data-wylyn-setting="infill">
              <option value="default">Par défaut</option>
              <option value="10">10 %</option>
              <option value="15">15 %</option>
              <option value="20">20 %</option>
              <option value="25">25 %</option>
              <option value="50">50 %</option>
              <option value="100">100 %</option>
            </select>
          </label>

          <label>
            Hauteur de couche
            <select data-wylyn-setting="layer">
              <option value="default">Par défaut</option>
              <option value="0.12">0,12 mm</option>
              <option value="0.16">0,16 mm</option>
              <option value="0.20">0,20 mm</option>
              <option value="0.24">0,24 mm</option>
              <option value="0.28">0,28 mm</option>
            </select>
          </label>

          <label>
            Adhérence au plateau
            <select data-wylyn-setting="adhesion">
              <option value="default">Par défaut</option>
              <option value="auto">Brim automatique</option>
              <option value="off">Sans brim</option>
            </select>
          </label>
        </div>

        <div class="wylyn-settings-note-v1">
          Ces choix sont intégrés au fichier tranché.
          Modifier cette fenêtre après « Préparer » ne change
          pas un fichier déjà préparé.
          Température, vitesse, débit et G-code machine restent
          volontairement hors de cette interface.
        </div>

        <div class="wylyn-settings-actions-v1">
          <button
            type="button"
            data-wylyn-reset
          >
            Réinitialiser
          </button>

          <button
            type="button"
            data-wylyn-save
          >
            Enregistrer
          </button>
        </div>
      </section>
    `;

    document.body.appendChild(modal);

    const close = () => {
      modal.style.display = "none";
    };

    modal
      .querySelector(
        ".wylyn-settings-close-v1"
      )
      .addEventListener(
        "click",
        close
      );

    modal.addEventListener(
      "click",
      (event) => {
        if (event.target === modal) {
          close();
        }
      }
    );

    modal
      .querySelector(
        "[data-wylyn-reset]"
      )
      .addEventListener(
        "click",
        () => {
          const next =
            { ...defaults };

          save(next);
          fillForm(
            modal,
            next
          );
          syncButton();
        }
      );

    modal
      .querySelector(
        "[data-wylyn-save]"
      )
      .addEventListener(
        "click",
        () => {
          const next =
            { ...defaults };

          for (
            const element of
            modal.querySelectorAll(
              "[data-wylyn-setting]"
            )
          ) {
            next[
              element.dataset.wylynSetting
            ] = element.value;
          }

          save(next);
          syncButton();
          close();
        }
      );

    return modal;
  }

  function openModal() {
    const modal =
      ensureModal();

    fillForm(
      modal,
      load()
    );

    modal.style.display =
      "flex";
  }

  function installButton() {
    let button =
      document.getElementById(
        BUTTON_ID
      );

    if (button) {
      syncButton();
      return;
    }

    ensureStyle();

    button =
      document.createElement("button");

    button.id =
      BUTTON_ID;

    button.type =
      "button";

    button.innerHTML = `
      <span aria-hidden="true">⚙️</span>
      <span data-wylyn-settings-label>
        Paramètres d’impression
      </span>
    `;

    button.addEventListener(
      "click",
      openModal
    );

    document.body.appendChild(
      button
    );

    syncButton();
  }

  function installFetchHook() {
    if (
      window.__wylyn3dSafePrintSettingsFetchV1
    ) {
      return;
    }

    window.__wylyn3dSafePrintSettingsFetchV1 =
      true;

    const originalFetch =
      window.fetch.bind(window);

    window.fetch =
      async function (
        input,
        init
      ) {
        try {
          const url =
            typeof input === "string"
              ? input
              : input?.url || "";

          const method =
            String(
              init?.method
              || input?.method
              || "GET"
            ).toUpperCase();

          if (
            method === "POST"
            && /\/api\/mobile\/pipelines\/\d+\/prepare(?:\?|$)/
              .test(url)
            && init
            && typeof init.body === "string"
          ) {
            const payload =
              JSON.parse(init.body);

            const overrides =
              processOverrides();

            if (
              Object.keys(
                overrides
              ).length
            ) {
              payload.process_overrides =
                overrides;
            }
            else {
              delete payload.process_overrides;
            }

            init = {
              ...init,
              body:
                JSON.stringify(payload),
            };
          }
        }
        catch (error) {
          console.warn(
            "WYLYN3D_SAFE_PRINT_SETTINGS_UI_FIX_V3: prepare hook skipped",
            error
          );
        }

        return originalFetch(
          input,
          init
        );
      };
  }

  function initialise() {
    installFetchHook();
    installButton();

    /*
     * Pas de MutationObserver ici :
     * une synchro légère toutes les secondes suffit.
     */
    const timer =
      window.setInterval(
        syncButton,
        1000
      );

    window.addEventListener(
      "pagehide",
      () => {
        window.clearInterval(
          timer
        );
      },
      { once: true }
    );
  }

  if (
    document.readyState
    === "loading"
  ) {
    document.addEventListener(
      "DOMContentLoaded",
      initialise,
      { once: true }
    );
  }
  else {
    initialise();
  }
})();

// WYLYN3D_DOCK_COLLAPSE_V1 — rétraction du bandeau Bambuddy au scroll
(function() {
  "use strict";
  
  const DOCK_ID = "wylyn3dMobileNextActionDockV1";
  const COLLAPSED_CLASS = "w3d-dock-collapsed";
  const TAB_ID = "w3d-dock-collapse-tab";
  const STYLE_ID = "w3d-dock-collapse-style";
  
  let tab = null;
  let lastScrollY = 0;
  let ticking = false;
  let dockObserver = null;
  
  function injectStyle() {
    if (document.getElementById(STYLE_ID)) return;
    const style = document.createElement("style");
    style.id = STYLE_ID;
    style.textContent = `
      #${DOCK_ID} {
        transition: transform 0.35s cubic-bezier(0.4, 0, 0.2, 1), opacity 0.3s ease !important;
      }
      #${DOCK_ID}.${COLLAPSED_CLASS} {
        transform: translateX(calc(-100% - 20px)) !important;
        opacity: 0 !important;
        pointer-events: none !important;
      }
      #${TAB_ID} {
        position: fixed;
        left: 0;
        bottom: calc(env(safe-area-inset-bottom, 0px) + 58px + 10px);
        z-index: 9001;
        display: none;
        align-items: center;
        justify-content: center;
        width: 32px;
        height: 52px;
        padding: 0;
        border: 1px solid rgba(85, 213, 138, .55);
        border-left: none;
        border-radius: 0 14px 14px 0;
        background: rgba(15, 22, 29, .97);
        color: #55d58a;
        font-size: 16px;
        font-weight: 900;
        cursor: pointer;
        box-shadow: 2px 2px 14px rgba(0,0,0,.4);
        backdrop-filter: blur(10px);
        -webkit-tap-highlight-color: transparent;
        transition: transform 0.2s ease, opacity 0.2s ease;
      }
      #${TAB_ID}:active {
        transform: scale(0.92);
        background: rgba(25, 40, 35, .98);
      }
    `;
    document.head.appendChild(style);
  }
  
  function ensureTab() {
    if (tab) return;
    tab = document.createElement("button");
    tab.id = TAB_ID;
    tab.setAttribute("aria-label", "Tâche prête dans Bambuddy — appuyer pour afficher");
    tab.innerHTML = "▶";
    tab.addEventListener("click", function() {
      const d = document.getElementById(DOCK_ID);
      if (d) {
        d.classList.remove(COLLAPSED_CLASS);
        tab.style.display = "none";
      }
    });
    document.body.appendChild(tab);
  }
  
  function updateState() {
    const d = document.getElementById(DOCK_ID);
    if (!d) { ticking = false; return; }
    
    const style = getComputedStyle(d);
    const isVisible = style.display !== "none" && style.visibility !== "hidden";
    
    if (!isVisible) {
      if (tab) tab.style.display = "none";
      ticking = false;
      return;
    }
    
    ensureTab();
    
    const currentY = window.scrollY || window.pageYOffset || 0;
    const delta = currentY - lastScrollY;
    
    if (Math.abs(delta) < 6) {
      ticking = false;
      return;
    }
    
    if (delta > 0 && currentY > 40) {
      d.classList.add(COLLAPSED_CLASS);
      tab.style.display = "flex";
    } else if (delta < 0) {
      d.classList.remove(COLLAPSED_CLASS);
      tab.style.display = "none";
    }
    
    lastScrollY = currentY;
    ticking = false;
  }
  
  function onScroll() {
    if (!ticking) {
      window.requestAnimationFrame(updateState);
      ticking = true;
    }
  }
  
  function watchDock(d) {
    if (dockObserver) return;
    dockObserver = new MutationObserver(function() {
      const style = getComputedStyle(d);
      const isVisible = style.display !== "none";
      if (!isVisible && tab) {
        tab.style.display = "none";
        d.classList.remove(COLLAPSED_CLASS);
      }
    });
    dockObserver.observe(d, { attributes: true, attributeFilter: ["style"] });
  }
  
  function init() {
    injectStyle();
    window.addEventListener("scroll", onScroll, { passive: true });
    
    function tryInitDock() {
      const d = document.getElementById(DOCK_ID);
      if (d) {
        watchDock(d);
        lastScrollY = window.scrollY || 0;
      } else {
        setTimeout(tryInitDock, 400);
      }
    }
    tryInitDock();
  }
  
  if (document.readyState === "loading") {
    document.addEventListener("DOMContentLoaded", init);
  } else {
    init();
  }
})();

