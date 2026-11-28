"use strict";

// ============================================================
// WYLYN3D_PIPELINE_ELIGIBILITY_UI_V1
// Vérification uniquement.
// Aucun tranchage, aucune file, aucune impression.
// ============================================================

let mwEligibilityCurrentFile = null;

// ============================================================
// Affichage mobile du rapport d’éligibilité
// ============================================================

if (
  !document.getElementById(
    "mwEligibilityMobileStyles"
  )
) {
  const style =
    document.createElement("style");

  style.id =
    "mwEligibilityMobileStyles";

  style.textContent = `
    #makerworldEligibilityResult {
      width: 100%;
      max-width: 100%;
      min-width: 0;
      box-sizing: border-box;
    }

    #makerworldEligibilityResult .mw-result {
      display: block !important;
      width: 100% !important;
      max-width: 100% !important;
      min-width: 0 !important;
      box-sizing: border-box !important;
      overflow: hidden;
      text-align: left;
    }

    #makerworldEligibilityResult
      .mw-result-title {
      text-align: center;
      overflow-wrap: anywhere;
    }

    #makerworldEligibilityResult
      .mw-result-facts {
      display: flex !important;
      flex-wrap: wrap !important;
      justify-content: center;
      align-items: center;
      gap: 10px;
      width: 100%;
      min-width: 0;
    }

    #makerworldEligibilityResult
      .mw-result-facts > span {
      display: inline-block;
      min-width: 0;
      max-width: 100%;
      box-sizing: border-box;
      white-space: normal;
      overflow-wrap: anywhere;
      word-break: break-word;
      text-align: center;
    }

    #makerworldEligibilityResult ul {
      margin: 0;
      padding-left: 1.25rem;
    }

    #makerworldEligibilityResult li {
      margin: 0.55rem 0;
      overflow-wrap: anywhere;
      word-break: break-word;
    }

    #makerworldEligibilityResult
      .mw-list-item {
      min-width: 0;
      max-width: 100%;
      box-sizing: border-box;
      overflow-wrap: anywhere;
      word-break: break-word;
    }

    #makerworldEligibilityResult
      .mw-details {
      width: 100%;
      min-width: 0;
      max-width: 100%;
      box-sizing: border-box;
    }

    #makerworldEligibilityResult
      .mw-details pre {
      width: 100%;
      max-width: 100%;
      box-sizing: border-box;
      white-space: pre-wrap !important;
      overflow-wrap: anywhere;
      word-break: break-word;
      overflow-x: auto;
    }

    .mw-eligibility-note {
      display: flex;
      flex-direction: column;
      gap: 7px;
      width: 100%;
      min-width: 0;
      margin-top: 12px;
      padding: 14px;
      box-sizing: border-box;
      border: 1px solid
        rgba(230, 190, 80, 0.45);
      border-radius: 14px;
      background:
        rgba(230, 190, 80, 0.09);
      overflow-wrap: anywhere;
    }

    .mw-eligibility-note strong {
      color: #f0d785;
    }
  `;

  document.head.appendChild(style);
}

const mwEligibilityIssueLabels = {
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

  filament_unverified:
    "Le filament n’a pas pu être vérifié",

  no_class_matches:
    "Aucune imprimante ne correspond à cette classe",

  class_not_set:
    "Aucune classe d’imprimante n’est configurée",
};


function mwEligibilityIssueText(issue) {
  if (
    issue?.kind ===
    "filament_unverified"
  ) {
    const projectSlot =
      Number(issue?.slot_index);

    return Number.isInteger(projectSlot)
      ? (
          "Profil filament du projet " +
          `${projectSlot + 1} non vérifié`
        )
      : "Profil filament du projet non vérifié";
  }

  const label =
    mwEligibilityIssueLabels[issue?.kind] ||
    issue?.kind ||
    "Problème non identifié";

  const details = [];

  if (
    issue?.slot_index !== null &&
    issue?.slot_index !== undefined
  ) {
    details.push(
      `index ${issue.slot_index}`
    );
  }

  if (issue?.expected) {
    details.push(
      `attendu : ${issue.expected}`
    );
  }

  if (issue?.actual) {
    details.push(
      `détecté : ${issue.actual}`
    );
  }

  return details.length
    ? `${label} (${details.join(" · ")})`
    : label;
}


function mwEligibilityRenderIssues(issues) {
  if (
    !Array.isArray(issues) ||
    !issues.length
  ) {
    return `
      <p class="mw-muted">
        Aucun problème bloquant détecté.
      </p>
    `;
  }

  const unverifiedIssues =
    issues.filter(
      (issue) =>
        issue?.kind ===
        "filament_unverified"
    );

  const otherIssues =
    issues.filter(
      (issue) =>
        issue?.kind !==
        "filament_unverified"
    );

  const sections = [];

  if (otherIssues.length) {
    sections.push(`
      <ul>
        ${otherIssues
          .map(
            (issue) => `
              <li>
                ${mwEscapeHtml(
                  mwEligibilityIssueText(
                    issue
                  )
                )}
              </li>
            `
          )
          .join("")}
      </ul>
    `);
  }

  if (unverifiedIssues.length) {
    const count =
      unverifiedIssues.length;

    sections.push(`
      <div class="mw-eligibility-note">
        <strong>
          Vérification filament partielle
        </strong>

        <span>
          Le fichier contient
          ${count}
          ${
            count > 1
              ? "références de profils Bambu"
              : "référence de profil Bambu"
          }
          qui n’ont pas encore pu être
          rapprochées de l’inventaire.
        </span>

        <span>
          Ces références appartiennent au
          projet 3MF et ne correspondent pas
          nécessairement à des emplacements
          physiques de l’AMS.
        </span>
      </div>
    `);
  }

  return sections.join("");
}


function mwEligibilityTargetText(report) {
  if (report?.target_printer_name) {
    return report.target_printer_name;
  }

  if (report?.target_model_class) {
    return (
      `Classe ${report.target_model_class}`
    );
  }

  if (
    report?.target_kind ===
    "printer_class"
  ) {
    return "Classe d’imprimantes";
  }

  return "Imprimante cible";
}


function mwEligibilityRenderPrinterReports(
  reports
) {
  if (
    !Array.isArray(reports) ||
    !reports.length
  ) {
    return "";
  }

  return `
    <div style="margin-top: 18px;">
      <strong>
        Détail des imprimantes
      </strong>

      ${reports
        .map((report) => {
          const issues =
            Array.isArray(report?.issues)
              ? report.issues
              : [];

          return `
            <div class="mw-list-item">
              <strong>
                ${report?.ok ? "✅" : "❌"}
                ${mwEscapeHtml(
                  report?.printer_name ||
                  `Imprimante #${
                    report?.printer_id ?? "?"
                  }`
                )}
              </strong>

              ${
                report?.ok
                  ? `
                    <span>
                      Compatible
                    </span>
                  `
                  : mwEligibilityRenderIssues(
                      issues
                    )
              }
            </div>
          `;
        })
        .join("")}
    </div>
  `;
}


function mwEligibilitySetButtonState() {
  const select =
    $("makerworldPipelineSelect");

  const button =
    $("makerworldEligibilityButton");

  if (!select || !button) {
    return;
  }

  const pipelineId = Number(
    select.value
  );

  button.disabled = !(
    Number.isInteger(pipelineId) &&
    pipelineId > 0 &&
    Number.isInteger(
      mwEligibilityCurrentFile
        ?.library_file_id
    )
  );
}


async function mwEligibilityCheck() {
  const select =
    $("makerworldPipelineSelect");

  const button =
    $("makerworldEligibilityButton");

  const resultContainer =
    $("makerworldEligibilityResult");

  const pipelineId = Number(
    select?.value
  );

  const libraryFileId = Number(
    mwEligibilityCurrentFile
      ?.library_file_id
  );

  if (
    !Number.isInteger(pipelineId) ||
    pipelineId <= 0
  ) {
    showMessage(
      "Sélectionne un pipeline.",
      "error"
    );

    return;
  }

  if (
    !Number.isInteger(libraryFileId) ||
    libraryFileId <= 0
  ) {
    showMessage(
      "Aucun fichier Bambuddy valide.",
      "error"
    );

    return;
  }

  button.disabled = true;
  button.textContent =
    "Vérification…";

  resultContainer.className = "";
  resultContainer.innerHTML = `
    <p class="mw-muted">
      Vérification de l’imprimante,
      de l’AMS et des filaments…
    </p>
  `;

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
            libraryFileId,
        }),
      }
    );

    const issues =
      Array.isArray(report?.issues)
        ? report.issues
        : [];

    const printerReports =
      Array.isArray(
        report?.printer_reports
      )
        ? report.printer_reports
        : [];

    const target =
      mwEligibilityTargetText(report);

    const failedStyle = report?.ok
      ? ""
      : (
          "border-color: #a44848;" +
          "background: #401f22;"
        );

    resultContainer.innerHTML = `
      <div
        class="mw-result"
        style="${failedStyle}"
      >
        <div class="mw-result-title">
          ${
            report?.ok
              ? "Préparation compatible"
              : "Préparation bloquée"
          }
        </div>

        <div class="mw-result-facts">
          <span>
            ${mwEscapeHtml(target)}
          </span>

          <span>
            ${
              report?.ok
                ? "Au moins une imprimante convient"
                : "Aucune imprimante éligible"
            }
          </span>
        </div>

        <div style="margin-top: 18px;">
          ${mwEligibilityRenderIssues(
            issues
          )}
        </div>

        ${mwEligibilityRenderPrinterReports(
          printerReports
        )}

        <details class="mw-details">
          <summary>
            Voir le rapport technique
          </summary>

          <pre>${mwEscapeHtml(
            JSON.stringify(
              report,
              null,
              2
            )
          )}</pre>
        </details>
      </div>
    `;

    showMessage(
      report?.ok
        ? "La préparation est compatible."
        : "La préparation présente un blocage.",
      report?.ok
        ? "success"
        : "error"
    );
  }
  catch (error) {
    const message =
      error?.message ||
      "La vérification a échoué.";

    resultContainer.innerHTML = `
      <p class="mw-error-text">
        ${mwEscapeHtml(message)}
      </p>
    `;

    showMessage(
      message,
      "error"
    );
  }
  finally {
    button.textContent =
      "Vérifier la préparation";

    mwEligibilitySetButtonState();
  }
}


window.mwEligibilityShowPreparation =
  async function(importResult) {
    const parent =
      $("makerworldImportResult");

    if (!parent) {
      return;
    }

    mwEligibilityCurrentFile = {
      library_file_id: Number(
        importResult?.library_file_id
      ),
      filename:
        importResult?.filename ||
        "Fichier importé",
    };

    $("makerworldEligibilityBox")
      ?.remove();

    const box =
      document.createElement("div");

    box.id =
      "makerworldEligibilityBox";

    box.className =
      "mw-info-card";

    box.style.marginTop =
      "18px";

    box.innerHTML = `
      <h3>
        Préparer l’impression
      </h3>

      <p class="mw-muted">
        Fichier :
        <strong>
          ${mwEscapeHtml(
            mwEligibilityCurrentFile
              .filename
          )}
        </strong>
      </p>

      <label
        class="mw-label"
        for="makerworldPipelineSelect"
      >
        Pipeline
      </label>

      <select
        id="makerworldPipelineSelect"
        class="mw-url-input"
        style="width: 100%;"
        disabled
      >
        <option value="">
          Chargement des pipelines…
        </option>
      </select>

      <button
        id="makerworldEligibilityButton"
        class="mw-primary-button"
        type="button"
        style="
          width: 100%;
          margin-top: 14px;
        "
        disabled
      >
        Vérifier la préparation
      </button>

      <p class="mw-safety-note">
        Cette vérification ne tranche pas
        le fichier et ne lance aucune
        impression.
      </p>

      <div
        id="makerworldEligibilityResult"
        class="mw-hidden"
      ></div>
    `;

    parent.appendChild(box);

    const select =
      $("makerworldPipelineSelect");

    try {
      const data = await request(
        "/api/mobile/pipelines"
      );

      const pipelines =
        normalizeList(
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

      select.innerHTML = `
        <option
          value=""
          selected
          disabled
        >
          Choisis un pipeline…
        </option>

        ${pipelines
          .map(
            (pipeline) => `
              <option
                value="${pipeline.id}"
              >
                ${mwEscapeHtml(
                  pipeline.name ||
                  `Pipeline #${pipeline.id}`
                )}
              </option>
            `
          )
          .join("")}
      `;

      select.disabled = false;

      select.addEventListener(
        "change",
        mwEligibilitySetButtonState
      );

      $("makerworldEligibilityButton")
        ?.addEventListener(
          "click",
          mwEligibilityCheck
        );

      mwEligibilitySetButtonState();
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
  };