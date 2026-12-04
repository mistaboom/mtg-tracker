// Real, anonymous browser traffic only. No route interception, serial access or API token.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const { chromium } = require("playwright");
const { base, prefix, hashes, promoted, validation } = JSON.parse(fs.readFileSync(0, "utf8"));

async function check(browser) {
  const page = await browser.newPage({ serviceWorkers: "block" });
  const errors = [];
  page.on("pageerror", err => errors.push(err.name));
  page.setDefaultTimeout(15000);
  const destination = base + prefix;
  const response = await page.goto(promoted ? base + "install/" : destination);
  assert(response.ok());
  if (promoted && validation) {
    const link = page.locator('a[href="../' + prefix + '"]');
    await link.click();
  }
  await page.waitForURL(destination);
  await page.locator("#choose:enabled").waitFor();
  const checked = await page.evaluate(async ({ base, hashes, prefix }) => {
    if (!window.isSecureContext || document.URL !== base + prefix) throw Error("Wrong origin or directory");
    const files = new Map();
    for (const [name, expected] of Object.entries(hashes)) {
      const url = new URL(name, base);
      const response = await fetch(url, { mode: "same-origin", credentials: "omit",
        redirect: "error", cache: "no-store" });
      if (response.status !== 200 || response.url !== url.href) throw Error("Missing " + name);
      const bytes = await response.arrayBuffer();
      const digest = Array.from(new Uint8Array(await crypto.subtle.digest("SHA-256", bytes)),
        b => b.toString(16).padStart(2, "0")).join("");
      if (expected !== digest) throw Error("Wrong SHA-256 for " + name);
      files.set(url.href, { digest, bytes });
    }
    // Follow the module and package paths the installer actually uses. A file
    // inventory alone would miss stale relative links after a Pages relocation.
    const entry = document.querySelector('script[type="module"]').src;
    const configURL = new URL("release.js", entry).href;
    if (!files.has(entry) || !files.has(configURL)) throw Error("Unknown installer module");
    const config = (await import(configURL)).default;
    const manifest = new URL(config.manifest, document.baseURI);
    const file = files.get(manifest.href);
    if (config.fixture !== false || file?.digest !== config.sha256) throw Error("Wrong browser plan");
    const plan = JSON.parse(new TextDecoder().decode(file.bytes));
    if (plan.fixture !== false || plan.version !== prefix.split("/")[1] || plan.version !== config.version ||
        plan.builds.length !== 1 || plan.builds[0].chipFamily !== "ESP32-S3" ||
        plan.builds[0].parts.length !== 5) throw Error("Wrong version or board");
    for (const part of plan.builds[0].parts) {
      const asset = files.get(new URL(part.path, manifest).href);
      if (asset?.digest !== part.sha256 || asset.bytes.byteLength !== part.size)
        throw Error("Wrong factory bytes");
    }
    return files.size;
  }, { base, hashes, prefix });
  assert.deepEqual(errors, []);
  console.log("Chromium", browser.version(), "verified", checked, "anonymous SHA-256 hashes at", destination,
    promoted ? "through install/" : "before promotion");
}

(async () => {
  const browser = await chromium.launch();
  try { await check(browser); } finally { await browser.close(); }
})().catch(err => { console.error(err.message); process.exitCode = 1; });
