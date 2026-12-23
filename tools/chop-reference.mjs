// Prints the reference numbers of tests/test_song_chop.cpp: the page's own loopSecs, findHits and slicePoints, taken
// by name from thunder-plus/index.html and run on signals the test makes the same way.
//   node tools/chop-reference.mjs
import { readFileSync } from 'node:fs';

const html = readFileSync(new URL('../thunder-plus/index.html', import.meta.url), 'utf8');

// The text of a top-level `function name(...)`: up to the first line that is a lone closing brace.
function take(name) {
  const from = html.indexOf(`\nfunction ${name}(`);
  if (from < 0) throw new Error(`no function ${name}`);
  const to = html.indexOf('\n}\n', from);
  return html.slice(from, to + 3);
}

const src = [take('loopSecs'), take('findHits'), 'const sliceMemo = new Map();', take('slicePoints')].join('\n');
const kit = { voices: [] };
const { loopSecs, findHits, slicePoints } = new Function('kit', `${src}\nreturn {loopSecs, findHits, slicePoints};`)(kit);

// ---- The signals (keep in step with the test) ---------------------------------------------------------------------

const RATE = 48000;

// Decaying noise bursts from a fixed LCG, starting at the given samples.
function bursts(length, starts) {
  const d = new Float32Array(length);
  let x = 1, env = 0, next = 0;
  for (let i = 0; i < length; i++) {
    if (next < starts.length && i === starts[next]) { env = next % 2 ? 0.5 : 0.9; next++; }
    x = (Math.imul(x, 1664525) + 1013904223) >>> 0;
    d[i] = ((x >>> 8) / 8388608 - 1) * env;
    env *= 0.999;
  }
  return d;
}

// A loop of a sine, made by its recurrence (no libm), swelling in steps.
function sine(length) {
  const d = new Float32Array(length);
  const k = 1.9967;
  let a = 0, b = 0.0574;
  for (let i = 0; i < length; i++) {
    d[i] = a * (i % 12000 < 6000 ? 0.1 : 0.8);
    const c = k * b - a;
    a = b; b = c;
  }
  return d;
}

const signals = {
  bursts: bursts(96000, [0, 11000, 24000, 30500, 48000, 60000, 72100, 84000]),
  uneven: bursts(48000, [3000, 4000, 20000, 41000]),
  sine: sine(48000),
  silence: new Float32Array(48000),
  tiny: bursts(300, [0]),
};

const list = a => `{${a.join(', ')}}`;

console.log('// signal, length, the sum of its magnitudes');
for (const [name, d] of Object.entries(signals))
  console.log(`{"${name}", ${d.length}, ${d.reduce((a, v) => a + Math.abs(v), 0)}},`);

console.log('\n// signal, loop, slices, the points');
for (const [name, d] of Object.entries(signals)) {
  const whole = d.length / RATE;
  const cases = [[whole, 4], [whole, 8], [whole * 0.7, 8]];
  if (name === 'bursts' || name === 'uneven') cases.push([whole, 16], [whole, 64]);
  for (const [loop, n] of cases)
    console.log(`{"${name}", ${loop}, ${n}, ${list(findHits(d, RATE, loop, n))}},`);
}
// slicePoints with HITS off is the grid, which the sequencer computes itself.
kit.voices = [{ layers: [] }];
const grid = slicePoints(0, { slc: 4, smode: 0 }, signals.bursts, RATE);
if (grid.join() !== '0,0.5,1,1.5') throw new Error(`grid: ${grid}`);

console.log('\n// voice, frames, loop seconds');
const b64 = samples => Buffer.alloc(samples * 2).toString('base64');
const layer = (samples, more) => ({ on: true, type: 'sample', sample: { sr: 44100, b64: b64(samples) }, ...more });
const voices = [
  { layers: [{ on: true, type: 'sine' }] },
  { layers: [layer(22050)] },
  { tune: 7, layers: [{ on: false, type: 'sample' }, layer(30000, { tune: -2, fine: 35, a: 0.25, delay: 12 })] },
  { layers: [layer(10, { a: 0.5 })] },
  { layers: [layer(400000)] },
  { layers: [{ on: true, type: 'sample', sample: { ref: 'abc' } }, layer(1001, { tune: 12 })] },
];
for (const voice of voices) {
  // The page's kit after smpFromJSON: a sample has data when it came with b64.
  kit.voices = [{ ...voice, layers: voice.layers.map(L => L.sample && L.sample.b64
    ? { ...L, sample: { sr: L.sample.sr, data: { length: Buffer.from(L.sample.b64, 'base64').length / 2 } } } : L) }];
  const json = JSON.stringify(voice).replace(/"b64":"(A*=*)"/g, (_, s) => `"b64":"*${Buffer.from(s, 'base64').length / 2}"`);
  console.log(`{R"(${json})", 96000, ${loopSecs(0, { length: 96000 }, RATE)}},`);
}
