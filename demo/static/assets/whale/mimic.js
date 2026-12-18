// Emotion5_UNO_Mimic — milliseconds since the UNO accepts a command.
// The sketch's first reset precedes START. Its final vent precedes DONE.
(function (root) {
  "use strict";
  const RESET = 2000, SETTLE = 100, EXHAUST = 2000;
  const names = [null, "joy", "warm", "calm", "sad", "angry"];

  function build(mode) {
    const steps = [];
    let time = 0, round = 0;
    const rounds = [0, 2, 2, 2, 3, 4][mode];
    function add(phase, bags, ms, first, last = first) {
      if (!ms) return;
      steps.push({ phase, bags, ms, round, start: time, end: time + ms, first, last });
      time += ms;
    }
    function fill(bags, ms, hold, start = 0, peak = 4) {
      // Changing valves never resets the facial expression mid-sequence.
      add("settle", bags, SETTLE, steps.at(-1).last);
      add("fill", bags, ms, start, peak);
      add("hold", bags, hold, peak, peak === 4 ? 6 : peak);
    }
    function pulse(bags, rise, hold, fall) {
      fill(bags, rise, hold);
      add("vent", bags, fall, hold ? 7 : 5, 11);
    }
    add("reset", "ABC", RESET, null);
    for (round = 1; round <= rounds; round++) {
      switch (mode) {
        case 1:
          pulse("C", 190, 70, 300);
          pulse("B", 210, 70, 300);
          pulse("A", 240, 100, 360);
          add("pause", "", 180, 11);
          pulse("A", 150, 50, 400);
          break;
        case 2:
          fill("B", 170, 420, 0, 1);
          fill("A", 150, 200, 1, 2);
          fill("C", 150, 200, 2, 3);
          add("hold", "ABC", 2000, 4, 6);
          add("vent", "AC", 850, 7, 9);
          add("hold", "B", 700, 9);
          // Only the first round has its own B release.
          if (round < rounds) add("vent", "B", 850, 10, 11);
          break;
        case 3:
          for (const bag of "ABC") pulse(bag, 180, 900, 1500);
          break;
        case 4:
          pulse("A", 350, 1500, 500);
          add("pause", "", 100, 11);
          for (const bag of "ABC") pulse(bag, 250, 0, 150);
          if (round < rounds) add("between", "ABC", 800, 11);
          break;
        case 5:
          pulse("ABC", 300, 180, 450);
          break;
      }
    }
    const idleAt = time;
    round = 0;
    add("exhaust", "ABC", EXHAUST, null);
    return { name: names[mode], steps, rounds, firstFill: RESET + SETTLE, idleAt, total: time };
  }
  const patterns = names.map((name, i) => name && build(i));

  // Sample absolute time. Background tabs skip elapsed frames instead of replaying them.
  function sample(mode, elapsed) {
    const pattern = patterns[mode];
    const step = pattern?.steps.find(s => elapsed >= s.start && elapsed < s.end);
    if (!step || step.first === null) return { step, emotion: null, frame: 0 };
    const fraction = (elapsed - step.start) / step.ms;
    const frame = step.first + Math.floor(fraction * (step.last - step.first + 1));
    return { step, emotion: pattern.name, frame };
  }

  function createPlayer(draw, now = () => performance.now(), schedule = requestAnimationFrame,
                        cancel = cancelAnimationFrame) {
    let active = null, handle = null;
    function stop() {
      if (handle !== null) cancel(handle);
      handle = null;
      active = null;
      draw(null);
    }
    function tick() {
      const elapsed = now() - active.origin;
      if (elapsed >= patterns[active.mode].idleAt) return stop();
      draw(sample(active.mode, elapsed));
      handle = schedule(tick);
    }
    // Arm before an async write so a fast ACK/START cannot race its completion.
    function play(command, preview = false) {
      stop();
      const mode = Number(command);
      if (!patterns[mode]) return () => {};
      const run = { mode, origin: now() - (preview ? patterns[mode].firstFill : 0), started: preview };
      active = run;
      tick();
      return () => { if (active === run) stop(); };
    }
    function receive(line) {
      if (!active) return;
      if (/^(?:STOPPED|FAULT|READY|IDLE|ACK 0|VENT \/ pending mode: 0)\b/.test(line)) return stop();
      if (/^DONE\b/.test(line) && now() - active.origin >= RESET) return stop();
      const start = /^START (?:mode )?([1-5])$/.exec(line);
      if (start && !active.started && Number(start[1]) === active.mode) {
        // START is emitted after reset, immediately before the first valve change.
        active.started = true;
        active.origin = now() - RESET;
      }
    }
    return { play, receive, stop };
  }
  const api = { patterns, sample, createPlayer };
  if (typeof module !== "undefined" && module.exports) module.exports = api;
  else root.MomoTiming = api;
})(globalThis);
