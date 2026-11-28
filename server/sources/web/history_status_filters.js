// WYLYN3D_HISTORY_STATUS_FILTERS_UI_V1
(() => {
  "use strict";

  const PAGE_TARGET = 12;
  const MAX_AUTOMATIC_PAGES = 20;

  const FILTERS = [
    {key: "completed", label: "Terminées"},
    {key: "interrupted", label: "Interrompues"},
    {key: "archived", label: "Archivées"},
    {key: "all", label: "Toutes"},
    {key: "favorites", label: "★ Favoris"},
  ];

  const COMPLETED = new Set([
    "complete",
    "completed",
    "done",
    "finish",
    "finished",
    "success",
    "successful",
    "termine",
    "terminee",
  ]);

  const INTERRUPTED = new Set([
    "abort",
    "aborted",
    "cancel",
    "canceled",
    "cancelled",
    "error",
    "failed",
    "failure",
    "interrompu",
    "interrompue",
    "stopped",
  ]);

  const ARCHIVED = new Set([
    "archive",
    "archived",
    "archivee",
  ]);

  let currentFilter = "completed";
  let desiredVisible = PAGE_TARGET;
  let expectedTotal = null;
  let automaticLoading = false;
  let refreshTimer = null;
  let searchRefreshTimer = null;
  let mutationObserver = null;

  function normalise(value) {
    return String(value || "")
      .normalize("NFD")
      .replace(/[\u0300-\u036f]/g, "")
      .trim()
      .toLowerCase()
      .replace(/[\s_-]+/g, "");
  }

  function historyPanel() {
    return document.getElementById("printHistoryPanel");
  }

  function historyGrid() {
    return document.getElementById("historyGrid") ||
      historyPanel()?.querySelector(".history-grid") ||
      null;
  }

  function historyCards() {
    const grid = historyGrid();
    if (!grid) return [];
    return Array.from(grid.querySelectorAll(".history-item[data-history-id]"));
  }

  function classifyCard(card) {
    const badge = card.querySelector(".history-state");
    if (!badge) return "unknown";

    if (badge.dataset.wylynHistoryClass) {
      return badge.dataset.wylynHistoryClass;
    }

    const original = badge.textContent?.trim() || "";
    const key = normalise(original);
    let status = "unknown";

    if (COMPLETED.has(key)) {
      status = "completed";
      badge.textContent = "Terminée";
    } else if (INTERRUPTED.has(key)) {
      status = "interrupted";
      badge.textContent = key === "failed" || key === "failure" || key === "error"
        ? "Échouée"
        : "Interrompue";
    } else if (ARCHIVED.has(key)) {
      status = "archived";
      badge.textContent = "Archivée";
    }

    badge.dataset.wylynHistoryClass = status;
    badge.dataset.wylynHistoryOriginal = original;
    badge.classList.toggle("wylyn-history-state-interrupted", status === "interrupted");
    return status;
  }

  function isFavorite(card) {
    return Boolean(card.querySelector(".history-star"));
  }

  function cardMatches(card) {
    if (currentFilter === "all") return true;
    if (currentFilter === "favorites") return isFavorite(card);
    return classifyCard(card) === currentFilter;
  }

  function captureExpectedTotal() {
    const summary = document.getElementById("historySummary") ||
      historyPanel()?.querySelector(".history-summary");
    if (!summary) return;

    const text = summary.textContent || "";
    const match = text.match(/(\d+)\s+archives?/i);
    if (match) {
      expectedTotal = Number(match[1]);
    }
  }

  function countStatuses(cards) {
    const counts = {
      completed: 0,
      interrupted: 0,
      archived: 0,
      all: cards.length,
      favorites: 0,
    };

    cards.forEach((card) => {
      const status = classifyCard(card);
      if (Object.hasOwn(counts, status)) counts[status] += 1;
      if (isFavorite(card)) counts.favorites += 1;
    });

    return counts;
  }

  function isFullHistoryLoaded(cards) {
    return Number.isFinite(expectedTotal) && cards.length >= expectedTotal;
  }

  function counterText(key, counts, fullHistoryLoaded) {
    if (key === "all" && Number.isFinite(expectedTotal)) {
      return String(expectedTotal);
    }

    const count = counts[key] || 0;
    return fullHistoryLoaded ? String(count) : `${count}+`;
  }

  function installFilterButtons() {
    const panel = historyPanel();
    const row = panel?.querySelector(".history-filter-row");
    if (!row) return false;

    if (row.querySelector("[data-wylyn-history-status-filter]")) {
      return true;
    }

    row.querySelectorAll("[data-history-filter]").forEach((button) => {
      button.remove();
    });

    const fragment = document.createDocumentFragment();
    FILTERS.forEach((filter) => {
      const button = document.createElement("button");
      button.type = "button";
      button.className = "history-filter";
      button.dataset.historyFilter = filter.key;
      button.dataset.wylynHistoryStatusFilter = filter.key;
      button.innerHTML = `${filter.label} <span class="wylyn-history-filter-count" data-wylyn-history-count="${filter.key}"></span>`;
      fragment.append(button);
    });

    row.prepend(fragment);
    return true;
  }

  function filterDescription(visible) {
    const suffix = visible > 1 ? "s" : "";

    switch (currentFilter) {
      case "completed":
        return `${visible} impression${suffix} terminée${suffix}`;
      case "interrupted":
        return `${visible} impression${suffix} interrompue${suffix}`;
      case "archived":
        return `${visible} archive${suffix} non imprimée${suffix}`;
      case "favorites":
        return `${visible} favori${suffix}`;
      default:
        return `${visible} élément${suffix}`;
    }
  }

  function renderFilterState() {
    const panel = historyPanel();
    const grid = historyGrid();
    if (!panel || !grid) return;

    captureExpectedTotal();

    const cards = historyCards();
    const counts = countStatuses(cards);
    const fullHistoryLoaded = isFullHistoryLoaded(cards);
    let visible = 0;

    cards.forEach((card) => {
      const matches = cardMatches(card);
      card.classList.toggle("wylyn-history-filter-hidden", !matches);
      if (matches) visible += 1;
    });

    panel.querySelectorAll("[data-wylyn-history-status-filter]").forEach((button) => {
      const key = button.dataset.wylynHistoryStatusFilter;
      button.classList.toggle("active", key === currentFilter);
    });

    panel.querySelectorAll("[data-wylyn-history-count]").forEach((counter) => {
      const key = counter.dataset.wylynHistoryCount;
      counter.textContent = `(${counterText(key, counts, fullHistoryLoaded)})`;
    });

    const filterEmpty = grid.querySelector(".wylyn-history-filter-empty");
    if (cards.length > 0 && visible === 0) {
      if (!filterEmpty) {
        const empty = document.createElement("div");
        empty.className = "history-empty wylyn-history-filter-empty";
        empty.textContent = "Aucun élément dans cette catégorie.";
        grid.append(empty);
      }
    } else {
      filterEmpty?.remove();
    }

    const summary = document.getElementById("historySummary") ||
      panel.querySelector(".history-summary");
    if (summary && cards.length > 0) {
      const total = Number.isFinite(expectedTotal)
        ? ` sur ${expectedTotal}`
        : "";
      summary.textContent = `${filterDescription(visible)} · ${cards.length} chargé${cards.length > 1 ? "s" : ""}${total}`;
    }
  }

  function loadMoreButtonIsAvailable(button) {
    if (!button || button.disabled || button.hidden) return false;

    const row = button.closest(".history-more-row");
    if (row?.hidden) return false;

    const buttonStyle = window.getComputedStyle(button);
    if (buttonStyle.display === "none" || buttonStyle.visibility === "hidden") {
      return false;
    }

    if (row) {
      const rowStyle = window.getComputedStyle(row);
      if (rowStyle.display === "none" || rowStyle.visibility === "hidden") {
        return false;
      }
    }

    return true;
  }

  function waitForHistoryChange(previousCount, button) {
    return new Promise((resolve) => {
      const started = Date.now();
      const timer = window.setInterval(() => {
        const currentCount = historyCards().length;
        const finished = currentCount > previousCount ||
          !loadMoreButtonIsAvailable(button) ||
          Date.now() - started > 6000;

        if (finished) {
          window.clearInterval(timer);
          resolve(currentCount > previousCount);
        }
      }, 120);
    });
  }

  function visibleCardCount() {
    return historyCards().filter(cardMatches).length;
  }

  async function fillCurrentFilter() {
    if (automaticLoading) return;

    const button = document.getElementById("historyLoadMore");
    if (!button) return;

    automaticLoading = true;

    try {
      let pages = 0;
      let disabledWaits = 0;
      while (pages < MAX_AUTOMATIC_PAGES) {
        const cards = historyCards();
        if (visibleCardCount() >= desiredVisible) break;
        if (isFullHistoryLoaded(cards)) break;

        if (button.disabled) {
          disabledWaits += 1;
          if (disabledWaits > 35) break;
          await new Promise((resolve) => window.setTimeout(resolve, 180));
          continue;
        }

        disabledWaits = 0;
        if (!loadMoreButtonIsAvailable(button)) break;

        const before = cards.length;
        button.click();
        const changed = await waitForHistoryChange(before, button);
        if (!changed) break;

        pages += 1;
        renderFilterState();
      }
    } finally {
      automaticLoading = false;
      renderFilterState();
    }
  }

  function scheduleRefresh() {
    window.clearTimeout(refreshTimer);
    refreshTimer = window.setTimeout(() => {
      installFilterButtons();
      renderFilterState();
      fillCurrentFilter();
    }, 0);
  }

  function installStyles() {
    if (document.getElementById("wylynHistoryStatusFilterStyles")) return;

    const style = document.createElement("style");
    style.id = "wylynHistoryStatusFilterStyles";
    style.textContent = `
      /* WYLYN3D_HISTORY_STATUS_FILTERS_CSS_V1 */
      .wylyn-history-filter-count {
        color: var(--muted);
        font-size: .78em;
        font-variant-numeric: tabular-nums;
      }
      .history-filter.active .wylyn-history-filter-count {
        color: inherit;
      }
      .history-item.wylyn-history-filter-hidden {
        display: none !important;
      }
      .history-state.wylyn-history-state-interrupted {
        color: #ffd8a3;
        background: rgba(226, 145, 28, .17);
      }
      @media (max-width: 760px) {
        .history-filter-row .history-filter {
          flex: 1 1 auto;
        }
      }
    `;
    document.head.append(style);
  }

  function handlePanelClick(event) {
    const filter = event.target.closest("[data-wylyn-history-status-filter]");
    if (filter) {
      currentFilter = filter.dataset.wylynHistoryStatusFilter || "completed";
      desiredVisible = PAGE_TARGET;
      expectedTotal = null;
      scheduleRefresh();
      return;
    }

    const loadMore = event.target.closest("#historyLoadMore");
    if (loadMore && !automaticLoading) {
      desiredVisible = visibleCardCount() + PAGE_TARGET;
    }

    if (event.target.closest("#historyRefresh")) {
      desiredVisible = PAGE_TARGET;
      expectedTotal = null;
    }
  }

  function handleSearch() {
    desiredVisible = PAGE_TARGET;
    expectedTotal = null;
    window.clearTimeout(searchRefreshTimer);
    searchRefreshTimer = window.setTimeout(scheduleRefresh, 380);
  }

  function boot() {
    const panel = historyPanel();
    const grid = historyGrid();
    if (!panel || !grid) {
      window.setTimeout(boot, 250);
      return;
    }

    installStyles();
    installFilterButtons();

    panel.addEventListener("click", handlePanelClick, true);
    document.getElementById("historySearch")?.addEventListener("input", handleSearch);

    mutationObserver = new MutationObserver(scheduleRefresh);
    mutationObserver.observe(grid, {
      childList: true,
      subtree: true,
    });

    scheduleRefresh();
  }

  if (document.readyState === "loading") {
    document.addEventListener("DOMContentLoaded", boot, {once: true});
  } else {
    boot();
  }
})();
