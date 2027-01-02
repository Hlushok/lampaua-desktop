const path = require("node:path");
const fs = require("node:fs/promises");
const { existsSync, createReadStream } = require("node:fs");
const { createHash } = require("node:crypto");
const { spawn, execFile } = require("node:child_process");
const { promisify } = require("node:util");
const { electronNetFetch } = require("./utils/electronNetFetch");

const repository = "janeblower/tsr";
const releaseApi = `https://api.github.com/repos/${repository}/releases/latest`;
const sleep = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

function assetName(platform = process.platform, arch = process.arch) {
  const names = { x64: "x86_64", arm64: "aarch64", arm: "armv7" };
  if (platform === "win32")
    return arch === "x64" ? "tsr-windows-x86_64.zip" : null;
  if (platform === "darwin" && ["x64", "arm64"].includes(arch))
    return `tsr-macos-${names[arch]}`;
  if (platform === "linux" && names[arch]) return `tsr-linux-${names[arch]}`;
  return null;
}

class TsrManager {
  constructor({ app, store, downloadFile, notify }) {
    Object.assign(this, { app, store, downloadFile, notify });
    this.process = null;
    this.status = "stopped";
    this.downloadProgress = null;
    this.busy = false;
    this.starting = false;
  }

  getPlatformInfo() {
    const githubExeName = assetName();
    if (!githubExeName) throw new Error("TSR недоступний для цієї архітектури");
    const saveDir = path.join(this.app.getPath("userData"), "tsr");
    const savePath = path.join(
      saveDir,
      process.platform === "win32" ? "tsr.exe" : "tsr",
    );
    return {
      platform: process.platform,
      arch: process.arch,
      githubExeName,
      saveDir,
      savePath,
      downloadPath: savePath + ".download",
      dataDir: path.join(saveDir, "data"),
      useGst: false,
    };
  }

  async getLatestRelease() {
    const response = await electronNetFetch(releaseApi, {
      signal: AbortSignal.timeout(15000),
    });
    if (!response.ok) throw new Error(`TSR GitHub HTTP ${response.status}`);
    const release = await response.json();
    if (
      !/^v\d+\.\d+\.\d+$/.test(release.tag_name) ||
      release.draft ||
      release.prerelease ||
      !Array.isArray(release.assets)
    ) {
      throw new Error("Некоректний стабільний реліз TSR");
    }
    return { version: release.tag_name, name: "TSR", assets: release.assets };
  }

  async ensureDirectories() {
    await fs.mkdir(this.getPlatformInfo().dataDir, { recursive: true });
    return true;
  }

  async download(version = "latest", fromStart = false) {
    if (this.busy || this.process || (this.starting && !fromStart))
      return { success: false, message: "Спочатку зупиніть TSR" };
    this.busy = true;
    const info = this.getPlatformInfo();
    const extracted = info.downloadPath + ".exe";
    try {
      await fs.mkdir(info.dataDir, { recursive: true });
      await fs.rm(extracted, { force: true });
      const release = await this.getLatestRelease();
      if (version !== "latest" && version !== release.version)
        throw new Error("Версія TSR не відповідає перевіреному релізу");
      const asset = release.assets.find(
        (item) => item.name === info.githubExeName,
      );
      if (!asset || !/^sha256:[a-f0-9]{64}$/.test(asset.digest || ""))
        throw new Error("Відсутній файл TSR з контрольною сумою SHA-256");
      const url = `https://github.com/${repository}/releases/download/${release.version}/${info.githubExeName}`;
      this.downloadProgress = {
        received: 0,
        total: asset.size,
        percent: 0,
        file: info.githubExeName,
        version: release.version,
      };
      await this.downloadFile(url, info.downloadPath, (progress) => {
        this.downloadProgress = { ...this.downloadProgress, ...progress };
        this.notify("download-progress", { ...this.downloadProgress });
      });
      const stat = await fs.stat(info.downloadPath);
      if (!stat.size || stat.size !== asset.size)
        throw new Error("Неповний файл TSR");
      const hash = createHash("sha256");
      for await (const chunk of createReadStream(info.downloadPath))
        hash.update(chunk);
      if (`sha256:${hash.digest("hex")}` !== asset.digest)
        throw new Error("Контрольна сума TSR не збігається");
      let replacement = info.downloadPath;
      if (process.platform === "win32") {
        await promisify(execFile)(
          "powershell.exe",
          [
            "-NoProfile",
            "-NonInteractive",
            "-ExecutionPolicy",
            "Bypass",
            "-File",
            path.join(__dirname, "tsr/extract.ps1"),
            "-Archive",
            info.downloadPath,
            "-Destination",
            extracted,
          ],
          { windowsHide: true, timeout: 30000 },
        );
        replacement = extracted;
      } else await fs.chmod(replacement, 0o755);
      if (process.platform === "win32") {
        // Keep the author's complete distribution, including original notices.
        await fs.rename(
          info.downloadPath,
          path.join(info.saveDir, "distribution.zip"),
        );
      } else {
        const legal = path.join(info.saveDir, "licenses", release.version);
        await fs.mkdir(legal, { recursive: true });
        for (const name of [
          "LICENSE",
          "NOTICE",
          "Go.txt",
          "OxideAV.txt",
          "Rust.txt",
          "Solid.txt",
        ]) {
          const notice = release.assets.find((item) => item.name === name);
          if (!notice || !/^sha256:[a-f0-9]{64}$/.test(notice.digest || ""))
            throw new Error("Відсутня перевірена ліцензія TSR");
          const temporary = path.join(legal, name + ".download");
          try {
            await this.downloadFile(
              `https://github.com/${repository}/releases/download/${release.version}/${name}`,
              temporary,
            );
            const bytes = await fs.readFile(temporary);
            if (
              bytes.length !== notice.size ||
              "sha256:" + createHash("sha256").update(bytes).digest("hex") !==
                notice.digest
            )
              throw new Error("Контрольна сума ліцензії TSR не збігається");
            await fs.rename(temporary, path.join(legal, name));
          } finally {
            await fs.rm(temporary, { force: true }).catch(() => {});
          }
        }
      }
      await fs.rename(replacement, info.savePath);
      this.store.set("tsrVersion", release.version);
      this.store.set("tsrPath", info.savePath);
      return {
        success: true,
        version: release.version,
        path: info.savePath,
        useGst: false,
      };
    } catch (error) {
      return { success: false, message: error.message };
    } finally {
      await fs.rm(info.downloadPath, { force: true }).catch(() => {});
      await fs.rm(extracted, { force: true }).catch(() => {});
      this.downloadProgress = null;
      this.busy = false;
    }
  }

  async start() {
    if (this.process || this.busy || this.starting)
      return { success: false, message: "TSR уже запускається або працює" };
    const info = this.getPlatformInfo();
    this.starting = true;
    this.status = "starting";
    try {
      if (!existsSync(info.savePath)) {
        const downloaded = await this.download("latest", true);
        if (!downloaded.success) return downloaded;
      }
      const port = Number(this.store.get("tsPort", 8090));
      if (!Number.isInteger(port) || port < 1 || port > 65535)
        throw new Error("Некоректний порт TSR");
      await fs.mkdir(info.dataDir, { recursive: true });
      // An existing external/local server on this port belongs to its owner.
      try {
        const response = await electronNetFetch(
          `http://127.0.0.1:${port}/echo`,
          { signal: AbortSignal.timeout(700) },
        );
        if (response.ok)
          throw new Error(
            "Порт уже зайнятий сервером. Виберіть інший порт для локального TSR",
          );
      } catch (error) {
        if (error.message.startsWith("Порт уже")) throw error;
      }
      this.status = "starting";
      const child = spawn(
        info.savePath,
        ["--listen", `127.0.0.1:${port}`, "--dir", info.dataDir],
        {
          cwd: info.saveDir,
          windowsHide: true,
          stdio: ["ignore", "pipe", "pipe"],
        },
      );
      this.process = child;
      let failure;
      child.on("error", (error) => {
        failure = error;
        this.status = "error";
        if (this.process === child) this.process = null;
      });
      child.on("exit", (code, signal) => {
        if (this.process === child) this.process = null;
        this.status = "stopped";
        this.notify("exit", { code, signal });
      });
      for (const stream of ["stdout", "stderr"])
        child[stream].on("data", (bytes) =>
          this.notify(stream, bytes.toString()),
        );
      const deadline = Date.now() + 10000;
      while (Date.now() < deadline && this.process === child && !failure) {
        try {
          const response = await electronNetFetch(
            `http://127.0.0.1:${port}/echo`,
            { signal: AbortSignal.timeout(500) },
          );
          if (response.ok) {
            const version = (await response.text()).trim();
            if (!/tsr/i.test(version))
              throw new Error("На порту відповідає інший сервер");
            this.version = version;
            this.status = "running";
            return {
              success: true,
              message: "TSR запущено",
              pid: child.pid,
              port,
              version,
              gstSupported: false,
            };
          }
        } catch {
          /* Poll until the child is ready or exits. */
        }
        await sleep(100);
      }
      throw failure || new Error("TSR не запустився або порт зайнятий");
    } catch (error) {
      await this.stop();
      this.status = "error";
      return { success: false, message: error.message };
    } finally {
      this.starting = false;
    }
  }

  async stop() {
    const child = this.process;
    if (!child) return { success: true, message: "TSR зупинено" };
    await new Promise((resolve) => {
      const timer = setTimeout(() => {
        child.kill("SIGKILL");
      }, 5000);
      child.once("exit", () => {
        clearTimeout(timer);
        resolve();
      });
      child.kill(process.platform === "win32" ? "SIGINT" : "SIGTERM");
    });
    this.process = null;
    this.status = "stopped";
    return { success: true, message: "TSR зупинено" };
  }

  async restart() {
    await this.stop();
    return this.start();
  }
  async reinstall() {
    await this.stop();
    const result = await this.download();
    return result.success ? this.start() : result;
  }
  async isInstalled() {
    const info = this.getPlatformInfo();
    return {
      installed: existsSync(info.savePath),
      executableExists: existsSync(info.savePath),
      version: this.store.get("tsrVersion", null),
      path: info.savePath,
      dataDir: info.dataDir,
      useGst: false,
      gstMismatch: false,
    };
  }
  async checkForUpdate() {
    try {
      const release = await this.getLatestRelease();
      const current = this.store.get("tsrVersion", null);
      return {
        success: true,
        current,
        latest: release.version,
        hasUpdate: current !== release.version,
        useGst: false,
      };
    } catch (error) {
      return { success: false, message: error.message };
    }
  }
  async update() {
    const check = await this.checkForUpdate();
    if (!check.success) return check;
    if (!check.hasUpdate)
      return { success: false, message: "Встановлено останню версію TSR" };
    const running = !!this.process;
    await this.stop();
    const result = await this.download();
    if (running) {
      const started = await this.start();
      if (result.success && !started.success)
        return { ...result, startError: started.message };
    }
    return result;
  }
  async getVersion(port = this.store.get("tsPort", 8090)) {
    try {
      const response = await electronNetFetch(`http://127.0.0.1:${port}/echo`, {
        signal: AbortSignal.timeout(1500),
      });
      return response.ok ? (await response.text()).trim() : null;
    } catch {
      return null;
    }
  }
  async getServerInfo(port) {
    return {
      version: await this.getVersion(port),
      gstSupported: false,
      gstDetails: null,
      gstreamerVersion: null,
    };
  }
  async checkGstSupport() {
    return { supported: false };
  }
  async uninstall({ keepData = false } = {}) {
    if (this.busy || this.starting)
      return { success: false, message: "Зачекайте завершення операції TSR" };
    await this.stop();
    const info = this.getPlatformInfo();
    await fs.rm(info.savePath, { force: true });
    if (!keepData) {
      await fs.rm(info.dataDir, { recursive: true, force: true });
      await fs.rm(path.join(info.saveDir, "distribution.zip"), { force: true });
      await fs.rm(path.join(info.saveDir, "licenses"), {
        recursive: true,
        force: true,
      });
      if (
        existsSync(info.saveDir) &&
        (await fs.readdir(info.saveDir)).length === 0
      )
        await fs.rmdir(info.saveDir);
    }
    this.store.delete("tsrVersion");
    this.store.delete("tsrPath");
    return {
      success: true,
      message: keepData ? "TSR видалено, дані збережено" : "TSR видалено",
      keepData,
      useGst: false,
    };
  }
  getStatus() {
    const info = this.getPlatformInfo();
    return {
      engine: "tsr",
      status: this.status,
      running: !!this.process,
      pid: this.process?.pid || null,
      version: this.store.get("tsrVersion", null),
      path: info.savePath,
      host: "127.0.0.1",
      port: this.store.get("tsPort", 8090),
      dataDir: info.dataDir,
      executableDir: info.saveDir,
      installed: existsSync(info.savePath),
      useGst: false,
      gstSupported: false,
      serverVersion: this.version || null,
      gstMismatch: false,
      downloadProgress: this.downloadProgress
        ? { ...this.downloadProgress }
        : null,
    };
  }
}

module.exports = { TsrManager, assetName };
