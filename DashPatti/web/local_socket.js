// local_socket.js -- WebSocket-shaped shim over the wasm host.
// Loaded only by the Instant Games bundle (web/index.html).
let hostPromise = null;

// Start (or reuse) the wasm module early, while Facebook's loading screen is up.
window.prewarmHost = () => hostPromise ||
  (hostPromise = createHost().catch((e) => { hostPromise = null; throw e; }));

class LocalSocket {
  constructor() {
    this.readyState = 0;                 // 0 connecting, 1 open, 3 closed
    this.onopen = this.onmessage = this.onclose = this.onerror = null;
    this._api = null;
    this._host = null;
    this._timer = null;
    this._boot();
  }

  async _boot() {
    try {
      this._host = await window.prewarmHost();           // from game.js
      const wrap = (name, ret, args) => this._host.cwrap(name, ret, args);
      const api = {
        start:     wrap('host_start', null, ['number']),
        newMatch:  wrap('host_new_match', null, ['number', 'number', 'number', 'number']),
        nextRound: wrap('host_next_round', null, []),
        send:      wrap('host_send', null, ['string']),
        pump:      wrap('host_pump', null, []),
        next:      wrap('host_next', 'string', []),
        state:     wrap('host_state', 'string', []),
        coins:     wrap('host_coins', 'number', []),
        plan:      wrap('host_plan', 'string', ['number']),
        stop:      wrap('host_stop', null, []),
      };
      this._api = api;
      try {
        await window.fbRestoreFiles(this._host.FS);      // saved settings/stats/game
      } catch (e) {
        console.warn('restore failed; starting empty', e);
      }
      // ?fast=1 removes AI pacing so automated browser tests run quickly.
      const fast = /[?&]fast=1\b/.test(location.search);
      api.start(fast ? 1 : 0);
      this.readyState = 1;
      this.onopen && this.onopen({});
      this._drain();
      this._timer = setInterval(() => {
        api.pump(); this._drain(); this._maybeSave();
      }, 50);
    } catch (e) {
      console.error('host failed to start', e);
      this.onerror && this.onerror(e);
    }
  }

  _drain() {
    for (let m = this._api.next(); m; m = this._api.next())
      this.onmessage && this.onmessage({ data: m });
  }

  _maybeSave() { window.fbScheduleSave && window.fbScheduleSave(this._host.FS); }

  // ---- the game script's extras over the socket shape -----------------
  newMatch(seatCount, aiLevel, stake, seed) {
    if (this.readyState !== 1) return;
    this._api.newMatch(seatCount, aiLevel, stake, seed);
    this._drain();
  }
  nextRound() {
    if (this.readyState !== 1) return;
    this._api.nextRound();
    this._drain();
  }
  state() {
    return this._api ? JSON.parse(this._api.state()) : null;
  }
  coins() {
    return this._api ? this._api.coins() : 0;
  }
  plan(index) {
    if (!this._api) return null;
    const p = this._api.plan(index);
    return p ? JSON.parse(p) : null;
  }

  send(text) {
    if (this.readyState !== 1) return;
    this._api.send(text);
    this._drain();
  }

  close() {
    clearInterval(this._timer);
    this._api && this._api.stop();
    this.readyState = 3;
    this.onclose && this.onclose({});
  }
}

window.makeSocket = () => new LocalSocket();
