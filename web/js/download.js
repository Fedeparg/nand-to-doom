// The bytes at `url`. `progress(size, total)` is told how many are here, of how many; total is 0 when
// that is not known, and then there is no fraction to show.

// Content-Length counts what travels. If that was compressed the bytes that arrive here are others, and
// more. From another site the page may not even see whether it was.
function announced(headers, type) {
  if (type === "cors" || headers.get("Content-Encoding")) return 0;
  return Number(headers.get("Content-Length")) || 0;
}

export async function download(url, what, progress) {
  const response = await fetch(url);
  if (!response.ok) throw new Error(`${what} ${url}: HTTP ${response.status}`);
  let total = announced(response.headers, response.type);
  const parts = [];
  let size = 0;
  for (const reader = response.body.getReader(); ;) {
    const { done, value } = await reader.read();
    if (done) break;
    parts.push(value);
    size += value.length;
    if (size > total) total = 0; // whatever the reason, it was wrong
    progress(size, total);
  }
  const data = new Uint8Array(size);
  let at = 0;
  for (const p of parts) {
    data.set(p, at);
    at += p.length;
  }
  return data;
}
