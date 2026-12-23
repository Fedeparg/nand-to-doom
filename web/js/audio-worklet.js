// Plays interleaved s16 stereo chunks, resampling linearly from the guest's rate.

const START = 0.03; // seconds buffered before playing, against jitter
const LIMIT = 0.25; // more than this queued means the guest runs ahead: skip

class Player extends AudioWorkletProcessor {
  constructor() {
    super();
    this.left = new Float32Array(65536);
    this.right = new Float32Array(65536);
    this.mask = 65535;
    this.read = 0; // fractional frame position
    this.write = 0;
    this.rate = 22050;
    this.playing = false;
    this.report = { played: 0, audible: 0, dry: 0 }; // guest frames; times the queue ran empty
    this.blocks = 0;
    this.port.onmessage = ({ data }) => this.push(data.samples, data.rate);
  }

  push(samples, rate) {
    this.rate = rate;
    for (let i = 0; i < samples.length; i += 2) {
      this.left[this.write & this.mask] = samples[i] / 32768;
      this.right[this.write & this.mask] = samples[i + 1] / 32768;
      this.write++;
    }
    if (this.write - this.read > rate * LIMIT) this.read = this.write - rate * START;
  }

  process(_, [output]) {
    const [left, right] = output;
    const step = this.rate / sampleRate;
    if (!this.playing) this.playing = this.write - this.read >= this.rate * START;
    for (let i = 0; this.playing && i < left.length; i++) {
      const at = Math.floor(this.read);
      if (at + 1 >= this.write) {
        this.report.dry++;
        this.playing = false; // ran dry: the rest of the block stays silent
        break;
      }
      const f = this.read - at;
      const a = at & this.mask;
      const b = (at + 1) & this.mask;
      left[i] = this.left[a] + (this.left[b] - this.left[a]) * f;
      right[i] = this.right[a] + (this.right[b] - this.right[a]) * f;
      this.read += step;
      this.report.played += step;
      if (left[i] || right[i]) this.report.audible += step;
    }
    if (++this.blocks % 64 === 0) this.port.postMessage(this.report);
    return true;
  }
}

registerProcessor("n2d-player", Player);
