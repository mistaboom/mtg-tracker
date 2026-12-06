// Run with Node + Playwright Chromium. All responses are local and Web Serial
// is replaced before the first page script. Never generate a flashable trial site.
const assert = require("node:assert/strict");
const { createHash } = require("node:crypto");
const fs = require("node:fs");
const path = require("node:path");
const { inflateSync } = require("node:zlib");
const { chromium } = require("playwright");
const [root, bundle, screenshot] = process.argv.slice(2);
if (!root || !bundle) throw Error("Expected preview-directory esptool-js-bundle [screenshot.png]");
const read = name => fs.readFileSync(path.join(root, name));
const hash = data => createHash("sha256").update(data).digest("hex");
assert.equal(hash(fs.readFileSync(bundle)), "d6a4b0b7c9b747a7370cfa976164a962f56332d5faa7c3b45cdb95a2a8b1d456");
const base = "http://localhost/mtg-tracker/";
const driver = fs.readFileSync(path.join(__dirname, "../../installer/serial.js"), "utf8");

// Keep the real driver's guard logic, esptool-js image handling, compression,
// packet assembly, progress callbacks and digest decoding. Replace chip I/O.
function mockIO(ESPLoader, Transport) {
  Transport.prototype.disconnect = () => { events.push("disconnect"); };
  Object.assign(ESPLoader.prototype, {
    detectChip() {
      events.push("connect");
      this.applyDetectedChip(scenario === "chip" ? { CHIP_NAME: "ESP32" } : this.romFromChipId(9));
    },
    runStub() { this.IS_STUB = scenario !== "no-stub"; },
    readFlashId() { return (scenario === "small" ? 0x16 : 0x18) << 16; },
    async command(op, data = []) {
      if (op === 0x14) {
        const reply = new Uint8Array(22); // 20 security info bytes + two success status bytes
        reply[0] = scenario === "restricted" ? 4 : Number(scenario === "protected");
        reply[4] = Number(scenario === "encrypted");
        reply[12] = 9;
        return [0, reply];
      }
      const result = await stub(op, btoa(String.fromCharCode(...data)));
      return [0, Uint8Array.from([...result, 0, 0])];
    },
  });
}

function fakeFlash() {
  const bytes = Buffer.alloc(16 << 20, 0xa5);
  const ops = [];
  let address, length, blocks;
  function command(op, encoded) {
    ops.push(op);
    const data = Buffer.from(encoded, "base64");
    const word = i => data.readUInt32LE(i * 4);
    switch (op) {
      case 0x0b: assert.equal(word(1), bytes.length); break; // SPI parameters
      case 0xd0: bytes.fill(0xff); break;
      case 0x10: length = word(0); address = word(3); blocks = []; break;
      case 0x11:
        assert.equal(word(1), blocks.length);
        assert.equal(word(0), data.length - 16);
        blocks.push(data.subarray(16));
        break;
      case 0x12: {
        assert.equal(word(0), 1); // stay in downloader until all parts are verified
        const payload = inflateSync(Buffer.concat(blocks));
        assert.equal(payload.length, length);
        bytes.set(payload, address);
        break;
      }
      case 0x13:
        return [...createHash("md5").update(bytes.subarray(word(0), word(0) + word(1))).digest()];
      default: throw Error("Unexpected stub command " + op);
    }
    return [];
  }
  return { bytes, ops, command };
}

async function test(browser) {
  const page = await browser.newPage({ serviceWorkers: "block", viewport: { width: 1280, height: 960 } });
  page.setDefaultTimeout(8000);
  const failures = [];
  page.on("pageerror", err => failures.push(err.message));
  const ui = path.dirname(read("index.html").toString().match(/src="([^"]+\/install\.js)"/)[1]);
  const config = read(path.join(ui, "release.js")).toString();
  const release = JSON.parse(config.replace(/^export default\s*/, "").replace(/;\s*$/, ""));
  const manifest = path.normalize(release.manifest);
  const plan = JSON.parse(read(manifest));
  assert.equal(release.fixture, true);
  assert.equal(plan.fixture, true);
  assert.equal(hash(read(manifest)), release.sha256);
  const parts = plan.builds[0].parts;
  const asset = p => path.join(path.dirname(manifest), p.path);
  const promoted = JSON.stringify({ ...plan, fixture: false });
  const configMock = "export default " + JSON.stringify({ ...release, fixture: false, sha256: hash(promoted) });
  let mode, flash, corrupt;
  await page.addInitScript(() => {
    window.scenario = location.search.slice(1);
    window.events = [];
    Object.defineProperty(navigator, "serial", { value: scenario === "unsupported" ? undefined : {
      requestPort() {
        events.push("choose");
        if (scenario === "cancel") throw new DOMException("Cancelled", "NotFoundError");
        return { readable: true, getInfo: () => ({ usbVendorId: 0x303a, usbProductId: 0x1001 }) };
      },
    } });
    document.addEventListener("DOMContentLoaded", () => {
      window.updates = [];
      new MutationObserver(() => updates.push([document.querySelector("#status").textContent,
        document.querySelector("progress").value])).observe(document.querySelector("#status"), { childList: true });
    });
  });
  await page.exposeFunction("stub", (op, data) => {
    if (mode === "lost" && op === 0x11) throw Error("Cable disconnected");
    const result = flash.command(op, data);
    if (mode === "readback" && op === 0x13) result[0] ^= 1;
    return result;
  });

  // Virtual localhost project page. Only intercept the trial flags in this
  // isolated browser. Never write modified files or serve a network listener.
  await page.route("**/*", route => {
    const url = route.request().url();
    try {
      assert(url.startsWith(base), "unexpected request " + url);
      const name = new URL(url).pathname.slice(new URL(base).pathname.length) || "index.html";
      assert(!name.includes(".."));
      let body;
      if (mode !== "preview" && name === manifest) body = promoted;
      else if (mode !== "preview" && name === path.join(ui, "release.js")) body = configMock;
      else if (mode !== "preview" && name === path.join(ui, "driver.js")) body = driver;
      else if (mode !== "preview" && /\/esptool-js-[\d.]+\.js$/.test(name))
        body = `import {ESPLoader,Transport,getStubJsonByChipName} from "./bundle.js";
          const stubImage = await getStubJsonByChipName("ESP32-S3");
          if (!stubImage.decodedText.length || !stubImage.decodedData.length) throw Error("Missing S3 stub");
          (${mockIO})(ESPLoader, Transport); export {ESPLoader, Transport};`;
      else if (mode !== "preview" && name === path.join(ui, "bundle.js")) body = fs.readFileSync(bundle);
      else body = read(name);
      if (name === corrupt) {
        body = Buffer.from(body);
        body[body.length - 1] ^= 1; // Same length, so a size check alone cannot catch it.
      }
      const contentType = ({ ".html": "text/html", ".js": "text/javascript", ".css": "text/css",
        ".png": "image/png", ".json": "application/json" })[path.extname(name)] || "application/octet-stream";
      return route.fulfill({ body, contentType });
    } catch (err) {
      failures.push(err.message);
      return route.abort();
    }
  });
  const choose = page.locator("#choose"), install = page.locator("#install");
  const press = key => page.keyboard.press(key);
  const status = async text => {
    try { await page.getByRole("status").filter({ hasText: text }).waitFor({ timeout: 15000 }); }
    catch { throw Error(`${mode}: expected ${text}, saw ${await page.locator("#status").innerText()} ${failures}`); }
  };
  async function open(scenario, tamper) {
    mode = scenario;
    corrupt = tamper;
    flash = fakeFlash();
    await page.goto(base + "?" + mode);
    if (mode !== "unsupported") await page.waitForSelector("#choose:enabled", { state: "attached" });
  }
  async function select() {
    await choose.press("Enter");
    await page.waitForSelector("#agree:focus");
    assert(await install.isDisabled());
    assert.deepEqual(flash.ops, []);
    assert(!(await page.evaluate(() => events.includes("connect"))));
  }
  async function confirm() {
    await press("Space");
    await press("Tab");
    assert(await install.evaluate(el => el === document.activeElement));
    await press("Enter");
  }

  await open("preview");
  assert.deepEqual(await page.locator(".screens img").evaluateAll(async images =>
    Promise.all(images.map(async image => {
      await image.decode();
      return [image.src.split("/").pop(), image.naturalWidth, image.naturalHeight];
    }))), [["tracker.png", 480, 480], ["d8.png", 480, 480]]);
  if (screenshot) await page.screenshot({ path: screenshot, fullPage: true });
  await page.setViewportSize({ width: 320, height: 720 });
  assert(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth));
  await page.locator("#battery summary").focus();
  await press("Enter");
  assert(await page.locator("#battery[open]").getByText(/two-pin MX1.25 plug/).isVisible());
  assert(await page.locator("#battery[open]").getByText(/model 103030/).isVisible());
  assert(await page.locator("#battery[open]").getByText(/1,000 mAh/).isVisible());
  assert(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth));
  await press("Enter");
  await page.locator('a[href="#owners"]').click();
  await page.waitForSelector("#owners[open]");
  page.once("dialog", d => d.dismiss());
  await choose.press("Enter");
  await status("No port selected");
  page.once("dialog", d => d.accept());
  await select();
  await confirm();
  await status("No hardware was accessed");
  assert.deepEqual(await page.evaluate(() => events), []);
  assert.deepEqual(flash.ops, []);
  console.log("Preview, narrow layout, owner route and keyboard passed");

  await open("unsupported");
  await status("Web Serial is unavailable");
  assert(await choose.isDisabled());
  await open("cancel");
  await choose.press("Enter");
  await status("No port selected");
  assert.deepEqual(await page.evaluate(() => events), ["choose"]);
  await open("success");
  await select();
  await press("Tab");
  await press("Enter");
  await status("Cancelled before connecting");
  await select();
  await confirm();
  await status("All five parts verified");
  assert.deepEqual(await page.evaluate(() => events), ["choose", "choose", "connect", "disconnect"]);
  assert.deepEqual(flash.ops.slice(0, 2), [0x0b, 0xd0]);
  for (const op of [0xd0, 0x10, 0x12, 0x13])
    assert.equal(flash.ops.filter(n => n === op).length, op === 0xd0 ? 1 : 5);
  const expected = Buffer.alloc(16 << 20, 0xff);
  for (const part of parts) expected.set(read(asset(part)), part.offset);
  assert(flash.bytes.equals(expected), "compressed writes changed package bytes or left stale flash");
  const updates = await page.evaluate(() => window.updates);
  assert(updates.some(([s, n]) => s.includes("Writing part") && n > 0 && n < 80));
  assert(updates.some(([s]) => s.includes("Verifying part")));
  assert.equal(await page.getByRole("progressbar").evaluate(el => el.value), 100);
  console.log("Consent, real esptool-js compression, full-chip comparison, progress and five MD5 checks passed");

  for (const file of [manifest, ...parts.map(asset)]) {
    await open("tamper", file);
    await select();
    await confirm();
    await status("File check failed");
    assert.deepEqual(await page.evaluate(() => events), ["choose"]);
    assert.deepEqual(flash.ops, []);
  }
  for (const failure of ["chip", "small", "protected", "restricted", "encrypted", "no-stub", "lost", "readback"]) {
    await open(failure);
    await select();
    await confirm();
    const erased = ["lost", "readback"].includes(failure);
    await status(erased ? "Installation incomplete" : "Stopped before erasing");
    await status({ chip: "ESP32-S3 chip", small: "16 MB", protected: "unprotected", encrypted: "unprotected",
      lost: "Cable disconnected", readback: "Flash verification failed" }[failure]);
    assert.equal(flash.ops.includes(0xd0), erased);
    assert.deepEqual(await page.evaluate(() => events), ["choose", "connect", "disconnect"]);
    assert(await choose.isEnabled());
  }
  assert.deepEqual(failures, []);
  console.log("Unsupported browser, cancellation, six tampered downloads, chip and size guards, interruption and verification failure passed");
}

chromium.launch().then(async browser => {
  try { await test(browser); } finally { await browser.close(); }
}).catch(err => { console.error(err); process.exitCode = 1; });
