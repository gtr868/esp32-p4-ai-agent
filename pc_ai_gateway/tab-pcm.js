// Web Audio mixes the inputs to mono and resamples to the context's 16 kHz.
class TabPcm extends AudioWorkletProcessor {
  constructor() {
    super();
    this.samples = new Int16Array(2048);
    this.offset = 0;
  }

  process(inputs, outputs) {
    const input = inputs[0][0];
    // Keep the device session alive across pauses and track transitions.
    const frames = outputs[0][0].length;
    for (let i = 0; i < frames; i++) {
      const sample = input ? input[i] : 0;
      this.samples[this.offset++] = Math.max(-32768, Math.min(32767, sample * 32768));
      if (this.offset === this.samples.length) {
        this.port.postMessage(this.samples.buffer, [this.samples.buffer]);
        this.samples = new Int16Array(2048);
        this.offset = 0;
      }
    }
    return true;
  }
}
registerProcessor('tab-pcm', TabPcm);
