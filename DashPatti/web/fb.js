// fb.js -- FBInstant lifecycle and persistence for the Instant Games build.
// Defined before the inline game script; bootFacebook() is called from the
// boot section of game.html once `net` exists.
(function () {
  // Dot-free keys: the player-data API may reject names like "settings.json".
  const FILES = [
    { file: 'settings.json', key: 'settings' },
    { file: 'snapshot.json', key: 'snapshot' },
    { file: 'stats.json',    key: 'stats' },
  ];
  const lastSaved = {};
  let saveTimer = null;
  let lastFS = null;

  // The SDK script defines window.FBInstant even in a plain browser, where
  // initializeAsync()/player data calls never settle. Only treat it as the
  // Facebook host when it reports a platform; ?local=1 forces desktop mode.
  function fbPlatform() {
    if (/[?&]local=1\b/.test(location.search)) return null;
    const f = window.FBInstant;
    if (!f || !f.getPlatform) return null;
    try { return f.getPlatform() ? f : null; } catch { return null; }
  }

  window.fbRestoreFiles = async (FS) => {
    const f = fbPlatform();
    if (!f) return;                                // desktop test: empty MEMFS
    const data = await f.player.getDataAsync(FILES.map((f2) => f2.key));
    for (const { file, key } of FILES) {
      if (!data[key]) continue;
      FS.writeFile(file, data[key], { encoding: 'utf8' });
      lastSaved[key] = data[key];
    }
  };

  async function flushSave() {
    if (saveTimer) { clearTimeout(saveTimer); saveTimer = null; }
    const f = fbPlatform();
    if (!lastFS || !f) return;
    const out = {};
    for (const { file, key } of FILES) {
      try {
        const text = lastFS.readFile(file, { encoding: 'utf8' });
        if (text !== lastSaved[key]) out[key] = text;
      } catch { /* file not created yet */ }
    }
    if (!Object.keys(out).length) return;
    try {
      await f.player.setDataAsync(out);
      Object.assign(lastSaved, out);
    } catch (e) {
      console.warn('save failed', e);               // retried on the next change
    }
  }

  // The wasm host writes whole files; upload only what changed.
  window.fbScheduleSave = (FS) => {
    lastFS = FS;
    if (saveTimer) return;
    saveTimer = setTimeout(flushSave, 2000);
  };
  window.fbFlushSave = flushSave;

  async function bootFacebook() {
    const f = fbPlatform();
    if (!f) { net.connect(); return; }                  // local desktop test
    await f.initializeAsync();
    // Load the wasm host while the loading screen is up so progress can be
    // real. Replace the 100 with measured progress when it is wired.
    const hostReady = window.prewarmHost();
    f.setLoadingProgress(100);
    await f.startGameAsync();
    await hostReady;
    if (f.onPause) f.onPause(() => { flushSave(); });
    document.addEventListener('visibilitychange', () => {
      if (document.hidden) flushSave();
    });
    net.connect();
  }

  window.bootFacebook = bootFacebook;
})();
