// Runs the shipped page script against simulated browser inputs and captures its WebSocket frames.
const assert = require("node:assert/strict");
const { readFileSync } = require("node:fs");
const { resolve } = require("node:path");
const { runInNewContext } = require("node:vm");

const page = readFileSync(resolve(__dirname, "../atvroms/remote.html"), "utf8");
const script = page.match(/<script>([\s\S]*?)<\/script>/)[1];
const input = (dataset = {}) => ({
  dataset, callbacks: {}, attributes: {}, textContent: "", firstElementChild: {style: {}},
  classList: {toggle() {}, add() {}, remove() {}},
  addEventListener(name, callback) { this.callbacks[name] = callback; },
  showModal() { this.open = true; },
  close() { this.open = false; },
  focus() {},
  append(child) { child.parentElement = this; },
  removeAttribute(name) { delete this[name]; delete this.attributes[name]; },
  setAttribute(name, value) { this.attributes[name] = String(value); },
  replaceChildren(...options) { this.options = options; this.value = String(options[0]?.value || ""); },
  getBoundingClientRect() { return {x: 0, y: 0, width: 120, height: 120}; },
});
const elements = new Map(), frames = [], controller = [];
const screenshotRequests = [], remoteRequests = [], powerRequests = [], timers = new Map(), revoked = [];
const savedSession = new Map([["atv.power.key", "obsolete"]]);
let powerStatus = 202;
const byId = id => {
  if (!elements.has(id)) elements.set(id, input());
  return elements.get(id);
};
const keys = [input({bit: "5"}), input({bit: "4"}), input({bit: "6"})];
const players = [input({player: "1"}), input({player: "2"})];
const sticks = [input({stick: "0"}), input({stick: "2"})];
const powerOptions = ["reboot", "standby"].map(powerAction => input({powerAction}));
const surface = byId("surface");
surface.querySelectorAll = selector => (selector === "[data-player]" ? players : selector === "[data-bit]" ? keys : sticks);
surface.setPointerCapture = () => {};
let ws, animation, hitButton, clock = 0, timerId = 0;
const listeners = {};
const landscape = {matches: true, addEventListener(name, fn) { listeners[name] = fn; }};
const browser = {
  document: {hidden: false, body: input(), getElementById: byId,
    querySelectorAll: selector => selector === "[data-power-action]" ? powerOptions : [],
    querySelector: () => null,
    elementFromPoint: () => hitButton ? {closest: () => hitButton} : null,
    addEventListener(name, fn) { listeners[name] = fn; }},
  window: {isSecureContext: false, addEventListener(name, fn) { listeners[name] = fn; }},
  navigator: {getGamepads: () => controller},
  location: {protocol: "http:", host: "atv.test"},
  performance: {now: () => clock},
  requestAnimationFrame: fn => { animation = fn; },
  cancelAnimationFrame: () => { animation = null; },
  matchMedia: () => landscape,
  localStorage: {getItem: () => null, setItem() {}},
  sessionStorage: {getItem: key => savedSession.get(key), setItem: (key, value) => savedSession.set(key, value),
    removeItem: key => savedSession.delete(key)},
  setInterval() {},
  setTimeout(fn, delay) { timers.set(++timerId, {fn, delay}); return timerId; },
  clearTimeout(id) { timers.delete(id); },
  AbortController,
  URL: {createObjectURL: () => "blob:test-screenshot", revokeObjectURL: url => revoked.push(url)},
  fetch: (url, options) => {
    if (url === "/api/screenshot") return new Promise(resolve => screenshotRequests.push({signal: options.signal, resolve}));
    if (url.startsWith("/api/press?")) remoteRequests.push([url, options.method]);
    if (url.startsWith("/api/power?")) {
      powerRequests.push([url, options.method, Object.keys(options.headers).join(",")]);
      return Promise.resolve({ok: powerStatus === 202, status: powerStatus, json: async () => ({error: "Local network required"})});
    }
    return Promise.resolve({ok: true, json: async () => ({available: 3})});
  },
  Option: function (name, value) { this.name = name; this.value = value; },
  WebSocket: class {
    static OPEN = 1;
    constructor(url) { this.url = url; this.readyState = 1; this.bufferedAmount = 0; ws = this; }
    send(buffer) { frames.push(new DataView(buffer)); }
    close() { this.readyState = 3; this.onclose({code: 1000}); }
  },
};
runInNewContext(script, browser);
for (const type of ["gesturestart", "gesturechange"]) {
  let prevented = false;
  listeners[type]({preventDefault() { prevented = true; }});
  assert.equal(prevented, true);
}
assert.equal(screenshotRequests.length, 0);
assert.equal(byId("remoteView").hidden, true);
assert.equal(byId("gamepadView").hidden, false);
players[0].onclick();
assert.equal(byId("playerDialog").open, true);
assert.equal(byId("playerHeading").textContent, "Connect as Player 1?");
assert.equal(ws, undefined);
byId("cancelPlayer").onclick();
assert.equal(ws, undefined);
players[0].onclick();
byId("confirmPlayer").onclick();
assert.match(ws.url, /player=1$/);
ws.onmessage({data: '{"version":1,"player":1,"token":42}'});
assert.equal(players[0].attributes["aria-pressed"], "true");

function event(type, pointerId, target, x = 0, y = 0) {
  clock += 17;
  surface.callbacks[type]({
    type, pointerId, clientX: x, clientY: y, preventDefault() {},
    target: {closest: selector => target[selector] || null},
  });
}
const mask = () => frames.filter(packet => packet.getUint8(0) === 1).at(-1).getUint32(9, true);
const dpad = input(), faceGroup = {contains: button => button === keys[0] || button === keys[2]};
const face = {"[data-bit]": keys[0], "[data-slide-buttons]": faceGroup};
event("pointerdown", 11, {".gamepad-ring": dpad}, 82, 60);
assert.equal(mask(), 0); // Neutral inside the metal center.
event("pointermove", 11, {}, 110, 10);
assert.equal(mask(), (1 << 1) | (1 << 4));  // diagonal
event("pointerdown", 12, face);
assert.equal(mask(), (1 << 1) | (1 << 4) | (1 << 5));
event("pointermove", 11, {}, 10, 112);
assert.equal(mask(), (1 << 2) | (1 << 3) | (1 << 5));
event("pointercancel", 11, {});
assert.equal(mask(), 1 << 5);

controller.push({
  id: "Example MFi controller", index: 0, connected: true, mapping: "standard",
  axes: [0.5, 0, 0, 0],
  buttons: Array.from({length: 17}, (_, i) => ({pressed: i === 1, value: i === 1 ? 1 : 0})),
});
clock += 17;
animation(clock);
assert.equal(mask(), (1 << 5) | (1 << 6));  // physical and touchscreen together
assert.equal(frames.at(-1).getInt8(13), 64);
assert.equal(byId("physicalLed").dataset.connected, "true");
event("lostpointercapture", 12, {});
assert.equal(mask(), 1 << 6);
controller.length = 0;
listeners.gamepaddisconnected();
assert.equal(mask(), 0);

event("pointerdown", 13, face);
assert.equal(mask(), 1 << 5);
hitButton = keys[2];
event("pointermove", 13, {});
assert.equal(mask(), 1 << 6);
hitButton = keys[1];
event("pointermove", 13, {});
assert.equal(mask(), 0);
event("pointerup", 13, {});

function key(type, code, key = "") {
  listeners[type]({code, key, target: {closest: () => null}, preventDefault() {}});
}
key("keydown", "ArrowRight");
key("keydown", "KeyZ");
key("keydown", "Digit1");
key("keydown", "KeyI");
key("keydown", "KeyH");
clock += 17;
animation(clock);
assert.equal(mask(), (1 << 4) | (1 << 5) | (1 << 11));
assert.equal(frames.at(-1).getInt8(14), -127);
assert.equal(frames.at(-1).getInt8(15), 127);
assert.equal(frames.at(-1).getUint8(17), 255);
key("keyup", "KeyZ");
assert.equal(mask(), (1 << 4) | (1 << 11));
listeners.blur();
assert.equal(mask(), 0);
assert.equal(frames.at(-1).getInt8(14), 0);
assert.equal(frames.at(-1).getInt8(15), 0);

assert.deepEqual([...page.matchAll(/data-bit="(\d+)">([YBAX])<\/button>/g)]
  .map(([, bit, letter]) => [letter, Number(bit)]), [["Y", 8], ["B", 6], ["A", 5], ["X", 7]]);
assert.match(page, /data-bit="17" aria-label="Menu \/ Home">MENU<\/button>/);

players[1].onclick();
assert.equal(byId("playerHeading").textContent, "Switch to Player 2?");
assert.match(ws.url, /player=1$/);
byId("confirmPlayer").onclick();
assert.match(ws.url, /player=2$/);
ws.onmessage({data: '{"version":1,"player":2,"token":41}'});
assert.equal(players[0].attributes["aria-pressed"], "false");
assert.equal(players[1].attributes["aria-pressed"], "true");
players[1].onclick();
assert.equal(byId("playerHeading").textContent, "Disconnect Player 2?");
assert.equal(players[1].attributes["aria-pressed"], "true");
byId("cancelPlayer").onclick();
assert.equal(players[1].attributes["aria-pressed"], "true");
players[1].onclick();
byId("confirmPlayer").onclick();
assert.equal(players[1].attributes["aria-pressed"], "false");

async function checkOrientation() {
  const flush = () => new Promise(resolve => setImmediate(resolve));
  const response = {ok: true, blob: async () => ({})};
  landscape.matches = false;
  listeners.change();
  assert.equal(byId("remoteView").hidden, false);
  assert.equal(byId("gamepadView").hidden, true);
  assert.equal(animation, null);
  assert.equal(screenshotRequests.length, 1);
  screenshotRequests[0].resolve(response);
  await flush();
  assert.equal(byId("screen").src, "blob:test-screenshot");
  assert.equal(timers.size, 1);
  const [{fn, delay}] = timers.values();
  assert.equal(delay, 5000);
  fn();
  assert.equal(screenshotRequests.length, 2);

  landscape.matches = true;
  listeners.change();
  assert.equal(screenshotRequests[1].signal.aborted, true);
  assert.equal(byId("screen").src, undefined);
  assert.deepEqual(revoked, ["blob:test-screenshot"]);
  screenshotRequests[1].resolve(response);
  await flush();
  assert.equal(timers.size, 0);
  assert.equal(byId("screen").src, undefined);
  assert.equal(screenshotRequests.length, 2);

  landscape.matches = false;
  listeners.change();
  assert.equal(screenshotRequests.length, 3);
  key("keydown", "ArrowRight", "ArrowRight");
  await flush();
  assert.deepEqual(remoteRequests, [["/api/press?button=right", "POST"]]);
  browser.document.hidden = true;
  listeners.visibilitychange();
  assert.equal(screenshotRequests[2].signal.aborted, true);
  assert.equal(timers.size, 0);

  browser.document.hidden = false;
  listeners.visibilitychange();
  assert.equal(byId("playerControls").parentElement, byId("portraitPlayers"));
  players[0].onclick();
  byId("confirmPlayer").onclick();
  const portraitSocket = ws;
  ws.onmessage({data: '{"version":1,"player":1,"token":32}'});
  key("keydown", "KeyZ", "z");
  assert.equal(mask(), 1 << 5);
  landscape.matches = true;
  listeners.change();
  assert.equal(byId("playerControls").parentElement, surface);
  assert.equal(ws, portraitSocket);
  assert.equal(mask(), 0);
  assert.equal(screenshotRequests[3].signal.aborted, true);
}

async function checkPowerConfirmation() {
  const event = {preventDefault() {}};
  assert.equal(savedSession.size, 0);
  assert.doesNotMatch(page, /type="password"|X-ATV-Power-Key/);
  byId("gamepadPower").onclick();
  powerOptions[0].onclick();
  assert.equal(powerRequests.length, 0);
  await byId("powerConfirmStep").onsubmit(event);
  assert.equal(byId("powerDialog").open, false);
  byId("gamepadPower").onclick();
  powerOptions[1].onclick();
  assert.equal(powerRequests.length, 1);
  powerStatus = 403;
  await byId("powerConfirmStep").onsubmit(event);
  assert.deepEqual(powerRequests, [["/api/power?action=reboot", "POST", "X-ATV"], ["/api/power?action=standby", "POST", "X-ATV"]]);
  assert.equal(byId("powerStatus").textContent, "Local network required");
}

checkOrientation().then(checkPowerConfirmation).then(() => {
  console.log("Verified input, orientation, and Power confirmation without a browser credential.");
}).catch(error => {
  console.error(error);
  process.exitCode = 1;
});
