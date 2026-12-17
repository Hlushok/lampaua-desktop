const { BrowserWindow, screen, shell } = require("electron");
const path = require("node:path");
const store = require("./storeManager");
const { setupPluginHandler } = require("./pluginHandler");
const { DEFAULT_LAMPA_URL, LEGACY_LAMPA_URL } = require("./lampaUrls");
const { isMpvEnabled } = require("./mpv/testMode");
const {
  buildIinaAutoplayUrl,
  resolveIinaAutoplayUrl,
} = require("./iinaAutoplay");

let mainWindow = null;

function getFullscreenConfig() {
  const mode = store.get("fullscreenMode", "last");
  const savedWindowState = store.get("windowState", {});

  switch (mode) {
    case "always":
      return { fullscreen: true, shouldShowFullscreen: true };
    case "never":
      return { fullscreen: false, shouldShowFullscreen: false };
    case "last":
      return {
        fullscreen: savedWindowState.fullscreen || false,
        shouldShowFullscreen: savedWindowState.fullscreen || false,
      };
    default:
      return { fullscreen: false, shouldShowFullscreen: false };
  }
}

function getMainWindow() {
  return mainWindow;
}

function saveWindowState(state) {
  store.set("windowState", state);
}

function loadWindowState() {
  const state = store.get("windowState");

  if (
    state &&
    typeof state === "object" &&
    "x" in state &&
    "y" in state &&
    "width" in state &&
    "height" in state
  ) {
    return state;
  }

  return null;
}

function createWindow() {
  const savedState = loadWindowState();
  const fullscreenConfig = getFullscreenConfig();
  const displays = screen.getAllDisplays();

  if (process.argv.includes("--dev")) {
    console.log("List displays:", displays);
  }

  let windowOptions = {
    minWidth: 800,
    minHeight: 600,
    icon: path.join(
      __dirname,
      "..",
      "..",
      "assets",
      process.platform === "win32" ? "win.ico" : "linux.png",
    ),
    webPreferences: {
      preload: path.join(__dirname, "..", "preload.js"),
      nodeIntegration: false,
      contextIsolation: true,
      // Lampa switches embedded audio tracks through HTMLMediaElement.audioTracks.
      enableBlinkFeatures: "AudioVideoTracks",
      enableRemoteModule: false,
      sandbox: false,
      contextMenu: false,
      webSecurity: Boolean(store.get("webSecurity")),
      backgroundThrottling: false,
    },
    backgroundColor: "#1d1f20",
    show: false,
    titleBarStyle: "default",
    // macOS must not receive fullscreen:false, which disables its native button.
    ...(process.platform === "darwin"
      ? {
          fullscreenable: true,
          ...(fullscreenConfig.fullscreen ? { fullscreen: true } : {}),
        }
      : { fullscreen: fullscreenConfig.fullscreen }),
  };

  let targetDisplay;
  if (savedState && savedState.displayId) {
    targetDisplay = displays.find((d) => d.id === savedState.displayId);
  }
  if (!targetDisplay) {
    targetDisplay = displays[0];
  }

  const displayBounds = targetDisplay.bounds;

  if (savedState && savedState.width && savedState.height) {
    const maxX = displayBounds.x + displayBounds.width - savedState.width;
    const maxY = displayBounds.y + displayBounds.height - savedState.height;

    windowOptions.x = Math.max(
      displayBounds.x,
      Math.min(savedState.x || 0, maxX),
    );
    windowOptions.y = Math.max(
      displayBounds.y,
      Math.min(savedState.y || 0, maxY),
    );
    windowOptions.width = savedState.width;
    windowOptions.height = savedState.height;
  } else {
    windowOptions.width = 1200;
    windowOptions.height = 800;
    windowOptions.x = displayBounds.x;
    windowOptions.y = displayBounds.y;
  }

  mainWindow = new BrowserWindow(windowOptions);

  mainWindow.setMenu(null);

  mainWindow.once("ready-to-show", () => {
    if (savedState && !fullscreenConfig.shouldShowFullscreen) {
      try {
        mainWindow.setBounds({
          x: windowOptions.x,
          y: windowOptions.y,
          width: windowOptions.width,
          height: windowOptions.height,
        });
      } catch (error) {
        console.error("Ошибка при установке границ окна:", error);
        mainWindow.setBounds({ x: 0, y: 0, width: 1200, height: 800 });
      }
    }

    mainWindow.show();

    if (process.platform === "darwin") {
      mainWindow.focus();
    }
  });

  const lampaUrl = store.get("lampaUrl");
  setupPluginHandler(mainWindow);
  if (isMpvEnabled()) {
    const window = mainWindow;
    const { attachMpvWindow, detachMpvWindow } = require("./mpv/manager");
    let readyToClose = false;
    window.on("close", (event) => {
      if (readyToClose) return;
      event.preventDefault();
      if (window.mpvClosing) return;
      window.mpvClosing = true;
      // A slow native frame must not keep an explicitly closed window open.
      const closeDeadline = setTimeout(() => {
        if (!window.isDestroyed()) window.destroy();
      }, 3000);
      closeDeadline.unref();
      detachMpvWindow(window)
        .catch(console.error)
        .finally(() => {
          clearTimeout(closeDeadline);
          readyToClose = true;
          if (!window.isDestroyed()) window.close();
        });
    });
    attachMpvWindow(window)
      .then(() => {
        if (!window.isDestroyed() && !window.mpvClosing)
          return window.loadURL(lampaUrl);
      })
      .catch(console.error);
  } else mainWindow.loadURL(lampaUrl);

  const saveState = () => {
    if (
      !mainWindow.isDestroyed() &&
      !mainWindow.isMaximized() &&
      !mainWindow.isMinimized() &&
      !mainWindow.isFullScreen()
    ) {
      const bounds = mainWindow.getBounds();
      const display = screen.getDisplayMatching(bounds);
      const isFullscreen = mainWindow.isFullScreen();

      const windowState = {
        x: bounds.x,
        y: bounds.y,
        width: bounds.width,
        height: bounds.height,
        displayId: display.id,
        maximized: mainWindow.isMaximized(),
        fullscreen: isFullscreen,
      };

      saveWindowState(windowState);
    }
  };

  mainWindow.on("move", saveState);
  mainWindow.on("resize", saveState);

  mainWindow.on("close", () => {
    if (!mainWindow.isDestroyed()) {
      const bounds = mainWindow.getNormalBounds
        ? mainWindow.getNormalBounds()
        : mainWindow.getBounds();
      const display = screen.getDisplayMatching(bounds);
      const isFullscreen = mainWindow.isFullScreen();

      const windowState = {
        x: bounds.x,
        y: bounds.y,
        width: bounds.width,
        height: bounds.height,
        displayId: display.id,
        maximized: mainWindow.isMaximized(),
        fullscreen: isFullscreen,
      };

      saveWindowState(windowState);
    }
  });

  mainWindow.on("closed", () => {
    mainWindow = null;
  });

  setupNavigationHandlers(mainWindow);
  setupErrorHandler(mainWindow);
  setupWindowOpenHandler(mainWindow);
  setupNativeFullscreenShortcut(mainWindow);
  setupFullscreenEvents(mainWindow);

  if (process.argv.includes("--dev")) {
    mainWindow.webContents.openDevTools();
  }

  return mainWindow;
}

// Use Lampa's built-in "Next episode" setting (playlist_next). It defaults
// to true in Lampa; there is no separate IINA-specific preference.
async function getIinaAutoplayUrl(mainWindow, externalUrl) {
  if (process.platform !== "darwin") return null;

  return resolveIinaAutoplayUrl(externalUrl, () =>
    mainWindow.webContents.executeJavaScript(
      "window.Lampa?.Storage?.field?.('playlist_next') ?? (localStorage.getItem('playlist_next') !== 'false')",
    ),
  );
}

async function openExternalPlayer(mainWindow, externalUrl) {
  let autoplayUrl = null;

  try {
    autoplayUrl = await getIinaAutoplayUrl(mainWindow, externalUrl);
  } catch (error) {
    console.warn("Could not read Lampa next-episode setting:", error);
  }

  try {
    await shell.openExternal(autoplayUrl || externalUrl);
  } catch (error) {
    console.error("Failed to open external player:", error);
    if (autoplayUrl) {
      try {
        await shell.openExternal(externalUrl);
      } catch (fallbackError) {
        console.error(
          "Failed to restore single-episode playback:",
          fallbackError,
        );
      }
    }
  }
}

function setupNavigationHandlers(mainWindow) {
  let isReloadingFromHandler = false;

  mainWindow.webContents.on(
    "did-start-navigation",
    (event, url, isInPlace, isMainFrame) => {
      const currentUrl = mainWindow.webContents.getURL();

      if (isMainFrame && url === currentUrl) {
        console.log("Reload request detected");

        if (!isReloadingFromHandler && event.initiator) {
          console.log("Preventing default reload and using Electron reload");
          event.preventDefault();

          isReloadingFromHandler = true;
          setTimeout(() => {
            mainWindow.webContents.reload();
            setTimeout(() => {
              isReloadingFromHandler = false;
            }, 100);
          }, 10);
        }
      }
    },
  );

  mainWindow.webContents.on("will-navigate", (event, navigationUrl) => {
    const parsedUrl = new URL(navigationUrl);
    const currentUrl = mainWindow.webContents.getURL();

    if (isInternalNavigation(parsedUrl, currentUrl)) {
      return;
    }

    // Keep single-episode playback unless this is a convertible IINA torrent.
    // The currently selected Lampa setting is read before opening the player.
    if (process.platform === "darwin" && buildIinaAutoplayUrl(navigationUrl)) {
      event.preventDefault();
      void openExternalPlayer(mainWindow, navigationUrl);
      return;
    }

    // исправление запуска плееров на MacOS
    const allowedProtocols = ["mpv:", "iina:", "infuse:", "senplayer:"];
    if (allowedProtocols.includes(parsedUrl.protocol)) {
      return;
    }

    if (parsedUrl.origin === "file://") {
      return;
    }
    event.preventDefault();

    if (["http:", "https:"].includes(parsedUrl.protocol)) {
      shell.openExternal(navigationUrl);
    }
  });
}

function isInternalNavigation(parsedUrl, currentUrl) {
  if (!["http:", "https:"].includes(parsedUrl.protocol)) {
    return false;
  }

  try {
    if (currentUrl) {
      const current = new URL(currentUrl);
      if (parsedUrl.origin === current.origin) {
        return true;
      }
    }
  } catch (error) {
    console.warn("Cannot parse current URL for navigation check:", error);
  }

  try {
    const lampaUrl = store.get("lampaUrl");
    if (lampaUrl) {
      const configured = new URL(lampaUrl);
      if (parsedUrl.origin === configured.origin) {
        return true;
      }
    }
  } catch (error) {
    console.warn("Cannot parse configured Lampa URL:", error);
  }

  return false;
}

function setupErrorHandler(mainWindow) {
  mainWindow.webContents.on(
    "did-fail-load",
    (event, errorCode, errorDescription, validatedURL) => {
      const errorHTML = `
        <div style="
          font-family: Arial, sans-serif;
          text-align: center;
          padding: 40px;
          color: #333;
          background-color: #f8f8f8;
          border: 1px solid #ddd;
          max-width: 600px;
          margin: 0 auto;
        ">
          <h1>Не вдалося завантажити LampaUa</h1>
          <p><strong>Код помилки:</strong> ${errorCode}</p>
          <p><strong>Опис:</strong> ${errorDescription}</p>
          <p><strong>Поточна адреса:</strong> ${validatedURL}</p>

          <div style="display: flex; gap: 10px; justify-content: center;">
            <button
              onclick="handleUrlReload('${DEFAULT_LAMPA_URL}')"
              style="
                padding: 10px 20px;
                background-color: #28a745;
                color: white;
                border: none;
                border-radius: 4px;
                cursor: pointer;
              "
            >
              https://kinohub.uk/
            </button>
            <button
              onclick="handleUrlReload('${LEGACY_LAMPA_URL}')"
              style="
                padding: 10px 20px;
                background-color: #007bff;
                color: white;
                border: none;
                border-radius: 4px;
                cursor: pointer;
              "
            >
              http://lampaua.mooo.com/
            </button>
          </div>
        </div>

        <script>
          async function handleUrlReload(url) {
            try {
              await window.electronAPI.store.set('lampaUrl', url);
              window.electronAPI.loadUrl(url);
            } catch (err) {
              console.error('Помилка:', err);
              alert('Не вдалося завантажити LampaUa: ' + err.message);
            }
          }
        </script>
      `;

      mainWindow.webContents.executeJavaScript(`
        document.write(${JSON.stringify(errorHTML)});
        document.close();
      `);
    },
  );
}

function setupWindowOpenHandler(mainWindow) {
  mainWindow.webContents.setWindowOpenHandler(({ url }) => {
    try {
      const parsedUrl = new URL(url);
      const currentUrl = mainWindow.webContents.getURL();

      if (isInternalNavigation(parsedUrl, currentUrl)) {
        mainWindow.loadURL(url);
        return { action: "deny" };
      }
    } catch (error) {
      console.warn("Cannot parse window open URL:", error);
    }

    void openExternalPlayer(mainWindow, url);
    return { action: "deny" };
  });
}

// Lampa's page key handlers can swallow ⌃⌘F before the menu accelerator runs.
// Handle it in before-input-event so native fullscreen still toggles.
// https://www.electronjs.org/docs/latest/api/web-contents#event-before-input-event
function setupNativeFullscreenShortcut(mainWindow) {
  if (process.platform !== "darwin") return;

  mainWindow.webContents.on("before-input-event", (event, input) => {
    if (
      input.type === "keyDown" &&
      input.key.toLowerCase() === "f" &&
      input.control &&
      input.meta &&
      !input.alt &&
      !input.shift
    ) {
      event.preventDefault();
      mainWindow.setFullScreen(!mainWindow.isFullScreen());
    }
  });
}

// Notify the renderer about native fullscreen transitions so its keyboard
// shortcuts do not have to guess the current window state.
function setupFullscreenEvents(mainWindow) {
  const notify = (isFullscreen) => {
    if (mainWindow.isDestroyed()) return;
    mainWindow.webContents.send("window-fullscreen-changed", isFullscreen);
  };

  mainWindow.on("enter-full-screen", () => notify(true));
  mainWindow.on("leave-full-screen", () => notify(false));
}

module.exports = {
  createWindow,
  getMainWindow,
};
