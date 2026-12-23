// How large to show the machine's screen, and whether to smooth it.
//
// mode: [width, height] of the video mode. room: what the page can give, in CSS pixels: `share`, the
// width that the screen gets anyway; `most`, the width that it may take from the console if it needs
// it; `height`. dpr: device pixels per CSS pixel.
//
// Counted in device pixels, because those are what must not come out uneven:
//   - a whole number of them per guest pixel, if that loses little size: every pixel equally large;
//   - more than twice, but not whole: square pixels all the same. One in a few is a device pixel
//     wider, which a game in 320x200 hides better than it hides blur;
//   - less than that: smoothed. Unsmoothed, letters would lose strokes, or have some doubled.
// Only a mode that does not fit in the share at its own size takes room from the console.

const LITTLE = 0.85; // of the size possible: how small a whole factor may make the screen

export function fit([w, h], room, dpr = 1) {
  const factor = (width) => Math.min((width * dpr) / w, (room.height * dpr) / h);
  let scale = factor(room.share);
  if (scale < 1) scale = Math.min(1, factor(Math.max(room.share, room.most)));
  const whole = Math.floor(scale);
  if (whole >= LITTLE * scale) scale = whole;
  return { width: (w * scale) / dpr, height: (h * scale) / dpr, smooth: scale !== whole && scale < 2 };
}
