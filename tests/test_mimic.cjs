const test = require('node:test');
const assert = require('node:assert/strict');
const { patterns, sample, createPlayer } = require('../demo/static/assets/whale/mimic.js');

// Measured from command acceptance, including reset and all valve changes.
for (const [mode, idleAt, rises] of [
  [1, 8040, 'C B A A C B A A'], [2, 13130, 'B A C B A C'], [3, 18080, 'A B C A B C'],
  [4, 15750, 'A A B C A A B C A A B C'], [5, 6120, 'ABC ABC ABC ABC']
]) {
  test('mode ' + mode + ' stays expressive until the final action ends', () => {
    assert.equal(sample(mode, 2099).emotion, null);
    const name = sample(mode, 2100).emotion;
    assert.ok(name);
    const {steps, total} = patterns[mode];
    assert.equal(steps.filter(s => s.phase === 'fill').map(s => s.bags).join(' '), rises);
    for (const step of steps.slice(2, -1)) {
      assert.equal(sample(mode, step.start).emotion, name);
      assert.equal(sample(mode, step.end - 1).emotion, name);
    }
    assert.equal(sample(mode, idleAt - 1).emotion, name);
    assert.equal(sample(mode, idleAt).emotion, null);
    assert.equal(sample(mode, total - 1).emotion, null);
    assert.equal(total, idleAt + 2000);
  });
}

test('both 800 ms gaps and the following valve changes keep the sad face', () => {
  for (const at of [6050, 10900]) {
    for (const dt of [0, 400, 799, 800, 899]) {
      const pose = sample(4, at + dt);
      assert.equal(pose.emotion, 'sad');
      assert.equal(pose.frame, 11);
      assert.equal(pose.step.phase, dt < 800 ? 'between' : 'settle');
    }
    assert.equal(sample(4, at + 900).step.phase, 'fill');
  }
});

test('warmth only releases B separately in the first round', () => {
  assert.equal(sample(2, 7989).step.bags, 'B');
  assert.equal(sample(2, 7989).step.phase, 'vent');
  assert.equal(sample(2, 13129).step.phase, 'hold');
  assert.equal(sample(2, 13130).step.phase, 'exhaust');
});

function simulated() {
  let time = 0, frame, state;
  const player = createPlayer(s => { state = s; }, () => time,
    callback => { frame = callback; return 1; }, () => { frame = null; });
  return { ...player, at(t) { time = t; frame?.(); return state?.emotion ?? null; } };
}

test('USB and Bluetooth START realign the first rise without adding a second reset', () => {
  for (const start of ['START 4', 'START mode 4']) {
    const p = simulated();
    p.play('4');
    p.at(2060);
    p.receive(start);
    assert.equal(p.at(2159), null);
    assert.equal(p.at(2160), 'sad');
    p.receive(start);
    assert.equal(p.at(15809), 'sad');
    assert.equal(p.at(15810), null);
  }
});

test('repeated commands restart, stale writes and late messages cannot revive a stopped run', () => {
  const p = simulated();
  const abort = p.play(4);
  assert.equal(p.at(2600), 'sad');
  p.play(4);
  abort();
  assert.equal(p.at(4600), null);
  assert.equal(p.at(4700), 'sad');
  p.play(5);
  p.receive('START mode 4');
  assert.equal(p.at(4800), null);
  assert.equal(p.at(6900), 'angry');
  p.play(0);
  p.receive('START 5');
  assert.equal(p.at(9600), null);
  p.play(2, true);
  assert.equal(p.at(9600), 'warm');
  p.receive('FAULT pump_timeout');
  assert.equal(p.at(9700), null);
});
