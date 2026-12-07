const { test } = require('node:test');
const assert = require('node:assert/strict');
const HC05BleTransport = require('../demo/static/assets/ble/hc05-ble.js');

function fixture() {
  const writes = [], lines = [], requests = [];
  const characteristic = new EventTarget();
  characteristic.properties = { write: true, notify: true };
  characteristic.startNotifications = async () => characteristic;
  characteristic.writeValueWithResponse = async bytes => { writes.push(new TextDecoder().decode(bytes)); };
  const device = new EventTarget();
  device.gatt = {
    connected: false,
    connect: async () => { device.gatt.connected = true; return device.gatt; },
    getPrimaryService: async uuid => {
      assert.equal(uuid, '0000ffe0-0000-1000-8000-00805f9b34fb');
      return { getCharacteristic: async charUuid => {
        assert.equal(charUuid, '0000ffe1-0000-1000-8000-00805f9b34fb');
        return characteristic;
      } };
    },
    disconnect: () => { device.gatt.connected = false; device.dispatchEvent(new Event('gattserverdisconnected')); }
  };
  const bluetooth = { requestDevice: async request => { requests.push(request); return device; } };
  const transport = new HC05BleTransport({ bluetooth, onLine: line => lines.push(line) });
  return { transport, characteristic, device, writes, lines, requests };
}

test('BLE uses the measured FFE1 UART, writes commands with response and joins split feedback', async () => {
  const f = fixture();
  await f.transport.connect();
  assert.equal(f.transport.connected, true);
  assert.deepEqual(f.requests[0].filters, [{ name: 'HC-05' }]);
  await Promise.all([f.transport.send('0\n'), f.transport.send('4\n')]);
  assert.deepEqual(f.writes, ['0\n', '4\n']);
  for (const fragment of ['ACK ', '0\r\nSTOP', 'PED\n']) {
    const bytes = new TextEncoder().encode(fragment);
    f.characteristic.value = new DataView(bytes.buffer);
    f.characteristic.dispatchEvent(new Event('characteristicvaluechanged'));
  }
  assert.deepEqual(f.lines, ['ACK 0', 'STOPPED']);
  await assert.rejects(f.transport.send('{"emotion":"4"}'), /只允许/);
  f.transport.disconnect();
  assert.equal(f.transport.connected, false);
  await assert.rejects(f.transport.send('1\n'), /断开/);
});

test('A notification setup failure releases the GATT connection', async () => {
  const f = fixture();
  f.characteristic.startNotifications = async () => { throw new Error('Notifications refused'); };
  await assert.rejects(f.transport.connect(), /Notifications refused/);
  assert.equal(f.device.gatt.connected, false);
  assert.equal(f.transport.connected, false);
});

test('Writes stay serialized and queued commands from a disconnected session are discarded', async () => {
  const f = fixture();
  await f.transport.connect();
  let finishFirst;
  f.characteristic.writeValueWithResponse = bytes => {
    f.writes.push(new TextDecoder().decode(bytes));
    return new Promise(resolve => { finishFirst = resolve; });
  };
  const first = f.transport.send('1');
  const oldQueued = assert.rejects(f.transport.send('5'), /断开/);
  await new Promise(setImmediate);
  assert.deepEqual(f.writes, ['1']);
  f.transport.disconnect();
  await f.transport.connect();
  const firstRejected = assert.rejects(first, /断开/);
  finishFirst();
  await firstRejected;
  await oldQueued;
  assert.deepEqual(f.writes, ['1']);
});

test('Connection loss during notification setup is not reported as ready', async () => {
  const f = fixture();
  f.characteristic.startNotifications = async () => { f.device.gatt.disconnect(); };
  await assert.rejects(f.transport.connect(), /取消或断开/);
  assert.equal(f.transport.connected, false);
});

test('Write-without-response modules are supported and incoming UTF-8 survives fragmented notifications', async () => {
  const f = fixture();
  f.characteristic.properties = { writeWithoutResponse: true, notify: true };
  f.characteristic.writeValueWithoutResponse = async bytes => {
    f.writes.push(new TextDecoder().decode(bytes));
  };
  await f.transport.connect();
  await f.transport.send('?');
  const bytes = new TextEncoder().encode('回执\n');
  for (const fragment of [bytes.slice(0, 1), bytes.slice(1)]) {
    f.characteristic.value = new DataView(fragment.buffer, fragment.byteOffset, fragment.byteLength);
    f.characteristic.dispatchEvent(new Event('characteristicvaluechanged'));
  }
  assert.deepEqual(f.writes, ['?']);
  assert.deepEqual(f.lines, ['回执']);
});

test('Reconnect rediscovers FFE1 and restores notifications without another picker', async () => {
  const f = fixture();
  await f.transport.connect();
  await f.transport.send('1');
  f.device.gatt.disconnect();
  const nextCharacteristic = new EventTarget();
  nextCharacteristic.properties = { write: true, notify: true };
  let subscribed = 0;
  nextCharacteristic.startNotifications = async () => { ++subscribed; };
  nextCharacteristic.writeValueWithResponse = async bytes => {
    f.writes.push(new TextDecoder().decode(bytes));
  };
  f.device.gatt.getPrimaryService = async () => ({ getCharacteristic: async () => nextCharacteristic });
  await Promise.all([f.transport.reconnect(), f.transport.reconnect()]);
  await f.transport.send('2');
  assert.equal(f.requests.length, 1);
  assert.equal(subscribed, 1);
  assert.equal(f.transport.characteristic, nextCharacteristic);
  const bytes = new TextEncoder().encode('ACK 2\n');
  nextCharacteristic.value = new DataView(bytes.buffer);
  nextCharacteristic.dispatchEvent(new Event('characteristicvaluechanged'));
  assert.deepEqual(f.writes, ['1', '2']);
  assert.deepEqual(f.lines, ['ACK 2']);
});

test('Failed writes invalidate the link and do not replay commands after reconnect', async () => {
  const f = fixture();
  await f.transport.connect();
  f.characteristic.writeValueWithResponse = async () => { throw new Error('GATT operation failed'); };
  await assert.rejects(f.transport.send('4'), /GATT operation failed/);
  assert.equal(f.transport.connected, false);
  f.characteristic.writeValueWithResponse = async bytes => { f.writes.push(new TextDecoder().decode(bytes)); };
  await f.transport.reconnect();
  await f.transport.send('0');
  assert.deepEqual(f.writes, ['0']);
});

test('Cancelling a pending connection cannot later mark it ready', async () => {
  const f = fixture();
  let finishNotifications;
  f.characteristic.startNotifications = () => new Promise(resolve => { finishNotifications = resolve; });
  const connecting = f.transport.connect();
  const rejected = assert.rejects(connecting, /取消或断开/);
  await new Promise(setImmediate);
  f.transport.disconnect();
  finishNotifications();
  await rejected;
  assert.equal(f.transport.connected, false);
  assert.equal(f.transport.device, null);
});

test('A GATT connection completing after cancellation is closed', async () => {
  const f = fixture();
  let finishConnect;
  f.device.gatt.connect = () => new Promise(resolve => {
    finishConnect = () => { f.device.gatt.connected = true; resolve(f.device.gatt); };
  });
  const connecting = f.transport.connect();
  const rejected = assert.rejects(connecting, /取消或断开/);
  await new Promise(setImmediate);
  f.transport.disconnect();
  finishConnect();
  await rejected;
  assert.equal(f.device.gatt.connected, false);
  assert.equal(f.transport.connected, false);
});
