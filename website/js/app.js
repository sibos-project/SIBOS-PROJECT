  let sidebarRestartPending = false;

  const SIDEBAR_RESTART_DELAY_MS = 3000;
  const SIDEBAR_RESTART_POLL_INTERVAL_MS = 750;
  const SIDEBAR_RESTART_RECONNECT_TIMEOUT_MS = 120000;

  function waitForSidebarRestartReconnect(status, confirm, close) {
    const sleep = (milliseconds) =>
      new Promise((resolve) => window.setTimeout(resolve, milliseconds));

    return (async () => {
      /* The device-side HTTP handler schedules esp_restart() three seconds
       * after sending its acknowledgement. Start probing after that window,
       * then wait through Wi-Fi and HTTP-server startup before reloading. */
      await sleep(SIDEBAR_RESTART_DELAY_MS);
      status.textContent = translateValue("Waiting for the device to come back online…");

      const deadline = Date.now() + SIDEBAR_RESTART_RECONNECT_TIMEOUT_MS;
      while (Date.now() < deadline) {
        const controller = new AbortController();
        const requestTimeout = window.setTimeout(() => controller.abort(), 1500);
        try {
          const response = await fetch("/?restart_probe=" + Date.now(), {
            method: "GET",
            cache: "no-store",
            credentials: "same-origin",
            signal: controller.signal
          });
          if (response.ok) {
            /* A root-page response proves the embedded web server is live. */
            window.location.reload();
            return;
          }
        } catch (_) {
          /* Expected while the ESP32 is rebooting or reconnecting to Wi-Fi. */
        } finally {
          window.clearTimeout(requestTimeout);
        }
        await sleep(SIDEBAR_RESTART_POLL_INTERVAL_MS);
      }

      sidebarRestartPending = false;
      status.textContent = translateValue(
        "The device has not reconnected yet. Reload this page when it is online.");
      status.className = "restart-dialog-status error";
      close.disabled = false;
      confirm.disabled = true;
    })();
  }

  /* Keep fixed mobile UI aligned with the browser's actually visible viewport.
   * Mobile Chrome can animate its URL/tab toolbar independently of the layout
   * viewport; VisualViewport events let the sidebar and its dimming backdrop
   * follow that animation instead of exposing the page underneath. */
  function updateMobileVisualViewport() {
    const viewport = window.visualViewport;
    const height = viewport ? viewport.height : window.innerHeight;
    const top = viewport ? viewport.offsetTop : 0;
    const root = document.documentElement;
    root.style.setProperty("--mobile-visual-viewport-top",
      Math.max(0, Math.round(top * 100) / 100) + "px");
    root.style.setProperty("--mobile-visual-viewport-height",
      Math.max(1, Math.ceil(height)) + "px");
  }

  function bindMobileVisualViewport() {
    let framePending = false;
    const scheduleUpdate = () => {
      if (framePending) return;
      framePending = true;
      window.requestAnimationFrame(() => {
        framePending = false;
        updateMobileVisualViewport();
      });
    };
    updateMobileVisualViewport();
    window.addEventListener("resize", scheduleUpdate, { passive: true });
    window.addEventListener("orientationchange", scheduleUpdate, { passive: true });
    window.addEventListener("pageshow", scheduleUpdate, { passive: true });
    if (window.visualViewport) {
      window.visualViewport.addEventListener("resize", scheduleUpdate, { passive: true });
      window.visualViewport.addEventListener("scroll", scheduleUpdate, { passive: true });
    }
  }

  function updateSidebarQuickActionDirection() {
    const viewport = $("#sidebar-quick-action-viewport");
    const next = $("#sidebar-quick-action-next");
    if (!viewport || !next) return;

    const showingPrevious = viewport.scrollLeft > 3;
    next.classList.toggle("is-previous", showingPrevious);
    const label = showingPrevious ? "Show previous device action" : "Show next device action";
    next.setAttribute("aria-label", label);
    next.setAttribute("title", label);
  }

  function updateSidebarQuickActionControls() {
    const track = $(".sidebar-quick-action-track");
    const viewport = $("#sidebar-quick-action-viewport");
    const next = $("#sidebar-quick-action-next");
    if (!track || !viewport || !next) return;
    const visibleActions = Array.from(track.children).filter((item) => !item.hidden);
    next.hidden = visibleActions.length < 2;
    if (visibleActions.length < 2) viewport.scrollLeft = 0;
    updateSidebarQuickActionDirection();
  }

  function openLearnMoreDialog() {
    $("#learn-more-dialog").hidden = false;
    $("#learn-more-close").focus();
  }

  function closeLearnMoreDialog() {
    $("#learn-more-dialog").hidden = true;
    $("#sidebar-learn-more-trigger").focus();
  }

  function openSidebarRestartDialog() {
    if (!state.auth.authenticated || !isAdminRole()) return;
    const status = $("#sidebar-restart-status");
    status.className = "restart-dialog-status";
    status.textContent = translateValue("The device will restart after you confirm.");
    $("#sidebar-restart-confirm").disabled = false;
    $("#sidebar-restart-close").disabled = false;
    $("#sidebar-restart-dialog").hidden = false;
    $("#sidebar-restart-close").focus();
  }

  function closeSidebarRestartDialog() {
    if (sidebarRestartPending) return;
    $("#sidebar-restart-dialog").hidden = true;
    $("#sidebar-restart-trigger").focus();
  }

  async function confirmSidebarRestart() {
    if (sidebarRestartPending || !state.auth.authenticated || !isAdminRole()) return;
    sidebarRestartPending = true;
    const status = $("#sidebar-restart-status");
    const confirm = $("#sidebar-restart-confirm");
    const close = $("#sidebar-restart-close");
    status.className = "restart-dialog-status pending";
    status.textContent = translateValue("Sending restart request…");
    confirm.disabled = true;
    close.disabled = true;

    try {
      const response = await fetch("/api/device/restart", {
        method: "POST",
        cache: "no-store",
        credentials: "same-origin",
        headers: { "Accept": "application/json" }
      });
      let data = {};
      try { data = await response.json(); } catch (_) {}
      if (!response.ok || data.ok !== true) {
        const reason = data.error === "ota_operation_active"
          ? "Restart is unavailable while a firmware update is active."
          : data.error === "administrator_required"
            ? "Administrator access is required to restart the device."
            : "Restart request could not be completed.";
        throw new Error(reason);
      }
      status.textContent = translateValue(
        "Restarting in 3 seconds. Keep the device powered on.");
      status.className = "restart-dialog-status pending";
      void waitForSidebarRestartReconnect(status, confirm, close);
    } catch (error) {
      sidebarRestartPending = false;
      status.textContent = translateValue(error.message || "Restart request could not be completed.");
      status.className = "restart-dialog-status error";
      confirm.disabled = false;
      close.disabled = false;
    }
  }

  function mountDialogOverlays() {
    const shell = $("#app-shell");
    const mainShell = $(".main-shell");
    if (!shell || !mainShell) return;
    $$(".storage-dialog-backdrop").forEach((overlay) => {
      if (overlay.parentElement !== shell || overlay.nextElementSibling !== mainShell) {
        shell.insertBefore(overlay, mainShell);
      }
    });
  }

  function bindEvents() {
    mountDialogOverlays();
    $("#auth-form").addEventListener("submit", submitAuthentication);
    $("#logout-button").addEventListener("click", logout);
    $("#telemetry-history-load").addEventListener("click", () => refreshTelemetryHistory(true));
    $("#telemetry-history-missing").addEventListener("change", () => refreshTelemetryHistory(true));
    $("#weather-location-form").addEventListener("submit", (event) => { event.preventDefault(); configureWeatherLocation(); });
    $("#weather-refresh-button").addEventListener("click", requestWeatherRefresh);
    bindWeatherChartEvents();
    bindFirmwareEvents();
    $("#users-logout-button").addEventListener("click", logout);
    $$("[data-page-target]").forEach((button) => button.addEventListener("click",() => showPage(button.dataset.pageTarget)));
    $("#menu-button").addEventListener("click",() => $("#sidebar").classList.contains("is-open") ? closeSidebar() : openSidebar());
    $("#sidebar-close").addEventListener("click",closeSidebar);
    const quickActionViewport = $("#sidebar-quick-action-viewport");
    const quickActionNext = $("#sidebar-quick-action-next");
    quickActionViewport.addEventListener("scroll", updateSidebarQuickActionDirection,
                                         { passive: true });
    quickActionNext.addEventListener("click",() => {
      const atStart = quickActionViewport.scrollLeft <= 3;
      quickActionViewport.scrollTo({left: atStart
                                          ? quickActionViewport.scrollWidth - quickActionViewport.clientWidth
                                          : 0,
                                    behavior:"smooth"});
    });
    updateSidebarQuickActionDirection();
    $("#sidebar-learn-more-trigger").addEventListener("click",openLearnMoreDialog);
    $("#learn-more-close").addEventListener("click",closeLearnMoreDialog);
    $("#learn-more-dialog").addEventListener("click",(event) => {
      if (event.target === $("#learn-more-dialog")) closeLearnMoreDialog();
    });
    $("#sidebar-restart-trigger").addEventListener("click",openSidebarRestartDialog);
    $("#sidebar-restart-close").addEventListener("click",closeSidebarRestartDialog);
    $("#sidebar-restart-confirm").addEventListener("click",confirmSidebarRestart);
    $("#sidebar-restart-dialog").addEventListener("click",(event) => {
      if (event.target === $("#sidebar-restart-dialog")) closeSidebarRestartDialog();
    });
    $("#file-refresh").addEventListener("click",refreshFiles);
    $("#file-new-folder-trigger").addEventListener("click",createStorageFolder);
    $("#file-download-selected-trigger").addEventListener("click",downloadSelectedFiles);
    $("#file-delete-selected-trigger").addEventListener("click",deleteSelectedEntries);
    $("#file-format-flash-trigger").addEventListener("click",formatInternalFlash);
    $("#file-upload-trigger").addEventListener("click",() => {
      if (state.auth.authenticated && isAdminRole() && isFilesystemSource() &&
          !state.filesUploadPending) {
        $("#file-upload-input").click();
      }
    });
    $("#file-upload-input").addEventListener("change",uploadSelectedFile);
    $("#terminal-command-form").addEventListener("submit", submitTerminalCommand);
    $("#terminal-command-clear").addEventListener("click", clearTerminalCommandOutput);
    $("#terminal-log-pause").addEventListener("click", () => {
      state.terminalLogPaused = !state.terminalLogPaused;
      setLanguageText($("#terminal-log-pause"),
                      state.terminalLogPaused ? "Resume" : "Pause");
      if (!state.terminalLogPaused) refreshTerminalLogs();
    });
    $("#terminal-log-clear").addEventListener("click", () => {
      state.terminalLogEntries = [];
      renderTerminalLogs();
    });
    $$(".terminal-filter").forEach((button) => {
      button.addEventListener("click", () => setTerminalLogFilter(button.dataset.terminalFilter));
    });
    $("#user-create-form").addEventListener("submit",createUserAccount);
    document.addEventListener("visibilitychange", syncVisitorNudgePolling);
    $("#admin-credentials-form").addEventListener("submit",updateAdminCredentials);
    $("#nvs-pin-form").addEventListener("submit",updateNvsPin);
    $("#member-password-form").addEventListener("submit",updateMemberPassword);
    $("#client-action-submit").addEventListener("click",submitClientAction);
    $("#remembered-session-refresh").addEventListener("click",refreshRememberedSessions);
    updateSidebarQuickActionControls();
    $("#remembered-revoke-all").addEventListener("click",revokeAllRememberedSessions);
    $("#client-action-close").addEventListener("click",closeClientActionDialog);
    $("#client-action-dialog").addEventListener("click",(event) => {
      if (event.target === $("#client-action-dialog")) closeClientActionDialog();
    });
    $("#member-password-close").addEventListener("click",closeMemberPasswordDialog);
    $("#member-password-dialog").addEventListener("click",(event) => {
      if (event.target === $("#member-password-dialog")) closeMemberPasswordDialog();
    });
    $("#account-role-submit").addEventListener("click",confirmAccountRoleChange);
    $("#account-role-select").addEventListener("change",updateAccountRoleDialogPreview);
    $("#account-role-close").addEventListener("click",closeAccountRoleDialog);
    $("#account-role-dialog").addEventListener("click",(event) => {
      if (event.target === $("#account-role-dialog")) closeAccountRoleDialog();
    });
    $("#account-delete-submit").addEventListener("click",confirmManagedUserDeletion);
    $("#account-delete-close").addEventListener("click",closeAccountDeleteDialog);
    $("#account-delete-dialog").addEventListener("click",(event) => {
      if (event.target === $("#account-delete-dialog")) closeAccountDeleteDialog();
    });
    $("#storage-dialog-close").addEventListener("click",closeStorageDialog);
    $("#storage-file-dialog").addEventListener("click",(event) => {
      if (event.target === $("#storage-file-dialog")) closeStorageDialog();
    });
    $("#file-path-home").addEventListener("click", navigateToFileRoot);
    $("#file-source-label").addEventListener("click", navigateToFileRoot);
    $$(".storage-source").forEach((button) => button.addEventListener("click",() => {
      const nextSource = ["sd", "flash", "nvs"].includes(button.dataset.storageSource)
        ? button.dataset.storageSource : "sd";
      if (state.filesSource === nextSource) {
        navigateToFileRoot();
        return;
      }
      state.filesSource = nextSource;
      state.filesPath = "/";
      state.filesNamespace = "";
      state.files = null;
      state.filesSelectedPaths.clear();
      closeStorageDialog();
      updateStorageSourceTabs();
      renderFilePathBreadcrumbs();
      refreshFiles();
    }));
    $("#theme-toggle").addEventListener("click",() => applyTheme(document.documentElement.dataset.theme === "dark" ? "light" : "dark"));
    $("#topbar-language-toggle").addEventListener("click",() => applyLanguage(state.language === "id" ? "en" : "id"));
    $$("[data-theme-choice]").forEach((button) => button.addEventListener("click",() => applyTheme(button.dataset.themeChoice)));
    $$("[data-language-choice]").forEach((button) => button.addEventListener("click",() => applyLanguage(button.dataset.languageChoice)));
    $$("[data-scale-choice]").forEach((button) => button.addEventListener("click",() => applyPageScale(button.dataset.scaleChoice)));
    $$("[data-output]").forEach((button) => button.addEventListener("click",() => setOutput(button.dataset.output)));
    window.addEventListener("hashchange",() => {
      const target = window.location.hash.slice(1);
      if (pageMeta[target]) showPage(target);
    });
    document.addEventListener("keydown",(event) => {
      if (event.key !== "Escape") return;
      if ($("#sidebar").classList.contains("is-open")) closeSidebar();
      else if (!$("#learn-more-dialog").hidden) closeLearnMoreDialog();
      else if (!$("#sidebar-restart-dialog").hidden) closeSidebarRestartDialog();
      else if (!$("#account-role-dialog").hidden) closeAccountRoleDialog();
      else if (!$("#account-delete-dialog").hidden) closeAccountDeleteDialog();
      else if (!$("#member-password-dialog").hidden) closeMemberPasswordDialog();
      else if (!$("#storage-file-dialog").hidden) closeStorageDialog();
      else if (!$("#client-action-dialog").hidden) closeClientActionDialog();
      else closeSidebar();
    });
  }

  let websiteIconGlyphTestTimer = null;

  function startWebsiteIconGlyphTest() {
    if (!WEBSITE_ICON_GLYPH_TEST_MODE || websiteIconGlyphTestTimer !== null) return;
    updateBatteryIcons(null);
    updateWebsiteWeatherGlyphTest();
    websiteIconGlyphTestTimer = window.setInterval(() => {
      websiteIconGlyphTestStep++;
      updateBatteryIcons(null);
      updateWebsiteWeatherGlyphTest();
    },1000);
  }

  async function loadWebsiteIconGlyphTestConfig() {
    if (WEBSITE_ICON_GLYPH_DEMO_MODE || WEBSITE_STATIC_DEMO_MODE) return;
    try {
      const response = await fetch("/api/ui/icon-test", {
        cache:"no-store", credentials:"same-origin",
        headers:{"Accept":"application/json"}
      });
      if (!response.ok) return;
      const config = await response.json();
      if (config && config.icon_glyph_test === true) {
        WEBSITE_ICON_GLYPH_TEST_MODE = true;
        startWebsiteIconGlyphTest();
      }
    } catch (_) {
      /* The config endpoint is board-only; static previews use their JS flag. */
    }
  }

  function init() {
    bindMobileVisualViewport();
    const savedTheme = storageGet("yotta-theme");
    const systemPrefersLight = window.matchMedia && window.matchMedia("(prefers-color-scheme: light)").matches;
    applyTheme(savedTheme || (systemPrefersLight ? "light" : "dark"));
    const savedLanguage = storageGet("yotta-language");
    applyPageScale(storageGet("yotta-page-scale"));
    applyLanguage(savedLanguage === "id" ? "id" : "en");
    startLanguageObserver();
    bindEvents();
    document.addEventListener("pointerdown", unlockBrowserAudio, { once: true, passive: true });
    document.addEventListener("keydown", unlockBrowserAudio, { once: true });
    formatClock();
    window.setInterval(formatClock,30000);
    if (WEBSITE_ICON_GLYPH_DEMO_MODE) {
      startWebsiteIconGlyphTest();
    } else if (!WEBSITE_STATIC_DEMO_MODE) {
      void loadWebsiteIconGlyphTestConfig();
    }
    if (WEBSITE_STATIC_DEMO_MODE) {
      /* The generated static preview is intentionally API-free. Reveal the
       * dashboard without creating a fake authenticated device session. */
      $("#auth-gate").hidden = true;
      $("#app-shell").hidden = false;
      $("#auth-user-chip").hidden = true;
      $("#logout-button").hidden = true;
      $("#topbar-connect-text").textContent = "STATIC PREVIEW";
      $("#sidebar-status-title").textContent = "Static preview";
      $("#sidebar-status-caption").textContent = "No ESP32-S3 connection";
      $("#device-live-dot").classList.remove("online");
      $("#sidebar-status-dot").classList.remove("online");
      const locationPanel = $("#weather-location-form")?.closest(".panel");
      if (locationPanel) locationPanel.hidden = true;
      $("#weather-refresh-button").hidden = true;
    } else {
      loadAuthStatus();
      window.setInterval(refreshStatus,1000);
      window.setInterval(refreshTelemetry,1000);
      window.setInterval(refreshTelemetryHistory,15000);
      window.setInterval(() => { if (state.activePage === "weather") refreshWeather(); },20000);
      window.setInterval(() => { if (state.activePage === "files" && !state.filesUploadPending) refreshFiles(); },15000);
      window.setInterval(() => { if (state.activePage === "users") refreshClients(); },1000);
      window.setInterval(() => {
        if (state.activePage === "terminal" && !state.terminalLogPaused) refreshTerminalLogs();
      },1000);
      window.setInterval(pollAuthenticationRestore, 5000);
    }
  }

  document.addEventListener("DOMContentLoaded",init,{once:true});
