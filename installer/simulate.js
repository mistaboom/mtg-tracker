// Only included in fixture previews. This module has no serial or device API.
export const fixture = true;
export function selectPort() {
  if (!window.confirm("Choose the simulated USB port? Cancel to try the missing port help."))
    throw new DOMException("Cancelled", "NotFoundError");
  return "sample";
}
export async function program(port, parts, report) {
  const pause = () => new Promise(resolve => setTimeout(resolve, 250));
  report("Erasing the sample board…", undefined, true);
  await pause();
  for (const [i, part] of parts.entries()) {
    report(`Writing part ${i + 1} of ${parts.length} · ${part.path}`, 80 * i / parts.length);
    await pause();
  }
  report("Verifying the sample installation…", 90);
  await pause();
}
