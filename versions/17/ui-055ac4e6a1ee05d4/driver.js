import { ESPLoader, Transport } from "./esptool-js-0.7.1.js";

export const fixture = false;
export const selectPort = () => navigator.serial.requestPort();

async function connect(loader) {
  await loader.detectChip();
  if (loader.chip?.CHIP_NAME !== "ESP32-S3") throw Error("Expected an ESP32-S3 chip.");
  const { chipId, parsedFlags, flashCryptCnt } = await loader.getSecurityInfo();
  if (chipId !== 9 || parsedFlags.SECURE_BOOT_EN || parsedFlags.SECURE_DOWNLOAD_ENABLE || flashCryptCnt !== 0)
    throw Error("This installer requires an unprotected, factory-standard ESP32-S3.");
  await loader.chip.postConnect(loader);
  await loader.runStub();
  if (!loader.IS_STUB || await loader.detectFlashSize() !== "16MB")
    throw Error("Could not confirm a working loader and 16 MB of flash.");

  // Match esptool.py flash_set_parameters, including access above 4 MiB.
  const params = new DataView(new ArrayBuffer(24));
  [0, 16 << 20, 65536, 4096, 256, 0xffff].forEach((n, i) => params.setUint32(i * 4, n, true));
  await loader.checkCommand("set SPI parameters", 0x0b, new Uint8Array(params.buffer));
}

export async function program(port, parts, report) {
  const transport = new Transport(port);
  const loader = new ESPLoader({ transport, baudrate: 115200 });
  try {
    await connect(loader);
    report("Erasing the whole board. Keep USB connected. This can take a minute.", undefined, true);
    await loader.eraseFlash();
    await loader.writeFlash({
      fileArray: parts.map(({ offset, data }) => ({ address: offset, data })),
      // Headers were checked against the build before signing or packaging.
      flashMode: "keep", flashFreq: "keep", flashSize: "keep", compress: true, eraseAll: false,
      reportProgress(i, sent, total) {
        const pct = Math.floor(100 * sent / total);
        report(`Writing part ${i + 1} of ${parts.length} · ${pct}% of ${parts[i].path}. Keep USB connected.`,
          80 * (i + sent / total) / parts.length);
      },
    });
    for (const [i, part] of parts.entries()) {
      report(`Verifying part ${i + 1} of ${parts.length} · ${part.path}. Keep USB connected.`,
        80 + 20 * i / parts.length);
      // The S3 stub exposes MD5 for readback. Downloads use SHA-256.
      if (await loader.flashMd5sum(part.offset, part.size) !== part.md5)
        throw Error("Flash verification failed for " + part.path);
    }
  } finally {
    if (port.readable || port.writable) await transport.disconnect();
  }
}
