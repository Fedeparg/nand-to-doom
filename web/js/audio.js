// Guest audio -> AudioWorklet. The browser allows sound only after a user gesture, so the
// context is created by `start()`; until then samples are dropped.

export class AudioOut {
  constructor() {
    this.node = null;
    this.starting = false;
    this.report = null; // what the worklet has played so far
  }

  async start() {
    if (this.starting) return;
    this.starting = true;
    try {
      const context = new AudioContext({ latencyHint: "interactive" });
      await context.audioWorklet.addModule(new URL("audio-worklet.js", import.meta.url));
      await context.resume();
      const node = new AudioWorkletNode(context, "n2d-player", { numberOfInputs: 0, outputChannelCount: [2] });
      node.port.onmessage = ({ data }) => { this.report = data; };
      node.connect(context.destination);
      this.node = node;
    } catch (error) {
      console.warn("no audio:", error);
    }
  }

  push(samples, rate) {
    this.node?.port.postMessage({ samples, rate }, [samples.buffer]);
  }
}
