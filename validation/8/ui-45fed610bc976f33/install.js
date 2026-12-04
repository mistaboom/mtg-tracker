import release from "./release.js";

const byId = id => document.getElementById(id);
const choose = byId("choose"), confirmPanel = byId("confirm"), agree = byId("agree");
const install = byId("install"), cancel = byId("cancel"), status = byId("status");
const progress = document.querySelector("progress");
const preview = release?.fixture;
let port, driver;

function show(text, error = false) {
  status.classList.toggle("error", error);
  status.textContent = (preview ? "Simulation · " : "") + text;
}

function ready(text, error = false) {
  port = null;
  agree.checked = false;
  install.disabled = true;
  confirmPanel.hidden = true;
  progress.hidden = true;
  choose.hidden = false;
  choose.disabled = false;
  show(text, error);
  choose.focus();
}

async function checked(url, expected, size) {
  const response = await fetch(url, { mode: "same-origin", redirect: "error" });
  if (!response.ok) throw Error("Could not download " + url.pathname);
  const data = new Uint8Array(await response.arrayBuffer());
  const hash = new Uint8Array(await crypto.subtle.digest("SHA-256", data));
  const hex = Array.from(hash, n => n.toString(16).padStart(2, "0")).join("");
  if (hex !== expected || (size !== undefined && size !== data.length))
    throw Error("File check failed for " + url.pathname);
  return data;
}

async function download() {
  // The site pins the entire offline-verified plan, including offsets and part hashes.
  const url = new URL(release.manifest, document.baseURI);
  const plan = JSON.parse(new TextDecoder().decode(await checked(url, release.sha256)));
  const [build] = plan.builds;
  if (plan.fixture !== preview || plan.version !== release.version || build.chipFamily !== "ESP32-S3")
    throw Error("Wrong release or chip family.");
  return Promise.all(build.parts.map(async part => ({
    ...part,
    data: await checked(new URL(part.path, url), part.sha256, part.size),
    md5: release.deviceHashes[part.path],
  })));
}

choose.onclick = async () => {
  if (!driver || choose.disabled) return;
  choose.disabled = true;
  try {
    // Keep the native chooser inside the user gesture. Never reuse a previous grant.
    port = await driver.selectPort();
    choose.hidden = true;
    confirmPanel.hidden = false;
    agree.checked = false;
    install.disabled = true;
    show("Port selected. Nothing has been erased.");
    agree.focus();
  } catch (err) {
    ready(err.name === "NotFoundError" || err.name === "AbortError"
      ? "No port selected. Nothing changed. Choose again or see the missing port help below."
      : "Couldn’t select a port. Check browser permissions and try again. " + err.message, true);
  }
};

agree.onchange = () => { install.disabled = !agree.checked; };
cancel.onclick = () => ready("Cancelled before connecting. Nothing was written.");

function leaving(event) {
  event.preventDefault();
  event.returnValue = true;
}

install.onclick = async () => {
  if (!port || !agree.checked || install.disabled) return;
  const selected = port;
  port = null;
  install.disabled = true;
  confirmPanel.hidden = true;
  progress.hidden = false;
  progress.removeAttribute("value");
  show("Checking all installation files before connecting…");
  status.focus();
  let started = false;
  window.addEventListener("beforeunload", leaving);
  try {
    const parts = await download();
    show("Connecting and checking the chip and flash size. Keep USB connected.");
    await driver.program(selected, parts, (message, percent, destructive = false) => {
      if (destructive) started = true;
      if (percent === undefined) progress.removeAttribute("value");
      else progress.value = percent;
      show(message);
    });
    progress.value = 100;
    show(preview ? "Finished. No hardware was accessed. On a real board, restart with BOOT released."
      : "All five parts verified. Fully power off, then power on with BOOT released. With USB power alone, unplug and reconnect. Check that the tracker opens and responds to touch.");
    status.focus();
    if (preview) {
      choose.textContent = "Run preview again";
      choose.hidden = choose.disabled = false;
    }
  } catch (err) {
    ready((started ? "Installation incomplete. The board may be erased. See recovery help before retrying. "
      : "Stopped before erasing. See installation help below. ") + err.message, true);
  } finally {
    window.removeEventListener("beforeunload", leaving);
  }
};

function openOwners() {
  if (location.hash === "#owners") byId("owners").open = true;
}
window.addEventListener("hashchange", openOwners);
openOwners();

async function init() {
  if (!release) return show("Installation is unavailable until the first public release.");
  if (!window.isSecureContext || !crypto.subtle)
    return show("Open the HTTPS installer in a desktop browser. Local previews need localhost.", true);
  if (!preview && typeof navigator.serial?.requestPort !== "function")
    return show("Web Serial is unavailable. Open this page in desktop Chrome or Edge and allow serial access.", true);
  try {
    driver = await import("./driver.js");
    if (driver.fixture !== preview) throw Error("Installer and release disagree.");
    choose.disabled = false;
    if (preview) install.textContent = "Simulate erase and install";
    show(preview ? "Use the sample port. No USB connection is needed."
      : "Ready to choose a port. Selection alone won’t write anything.");
  } catch {
    show("The installer could not load. Reload this page and check your connection.", true);
  }
}
init();
