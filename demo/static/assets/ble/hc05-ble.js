/* 适用于本次实测的HC-05兼容BLE模块：FFE0服务、FFE1 UART；不使用FFE2。 */
(function (root, factory) {
  const Transport = factory();
  if (typeof module === "object" && module.exports) module.exports = Transport;
  else root.HC05BleTransport = Transport;
})(globalThis, function () {
  "use strict";
  const SERVICE = "0000ffe0-0000-1000-8000-00805f9b34fb";
  const UART = "0000ffe1-0000-1000-8000-00805f9b34fb";

  return class HC05BleTransport {
    constructor({ bluetooth = globalThis.navigator?.bluetooth, onLine = () => {}, onDisconnect = () => {} } = {}) {
      this.bluetooth = bluetooth;
      this.onLine = onLine;
      this.onDisconnect = onDisconnect;
      this.device = null;
      this.characteristic = null;
      this.ready = false;
      this.generation = 0;
      this.connectionPromise = null;
      this.writeQueue = Promise.resolve();
      this.buffer = "";
      this.decoder = new TextDecoder();
      this.receive = event => {
        if (event.target !== this.characteristic) return;
        const value = event.target.value;
        const bytes = new Uint8Array(value.buffer, value.byteOffset, value.byteLength);
        this.buffer += this.decoder.decode(bytes, { stream: true });
        let newline;
        while ((newline = this.buffer.indexOf("\n")) !== -1) {
          const line = this.buffer.slice(0, newline).replace(/\r$/, "");
          this.buffer = this.buffer.slice(newline + 1);
          if (line) this.onLine(line);
        }
        if (this.buffer.length > 4096) this.buffer = this.buffer.slice(-4096);
      };
      this.disconnected = event => {
        if (event.target === this.device) this.clearSession(true);
      };
    }

    get connected() { return this.ready && !!this.device?.gatt?.connected; }
    connect() { return this.open(true); }
    // 重连已选择的设备，不再弹出设备选择框；必须重新获取服务和特征。
    reconnect() { return this.open(false); }

    open(allowPicker) {
      if (this.connected) return Promise.resolve();
      if (this.connectionPromise) return this.connectionPromise;
      const generation = this.generation;
      const operation = this.openSession(allowPicker, generation).finally(() => {
        if (this.connectionPromise === operation) this.connectionPromise = null;
      });
      this.connectionPromise = operation;
      return operation;
    }

    async openSession(allowPicker, generation) {
      const assertCurrent = () => {
        if (generation !== this.generation) throw new Error("蓝牙连接已取消或断开。");
      };
      let device = this.device;
      if (!device) {
        if (!allowPicker) throw new Error("请先点击连接HC-05蓝牙并选择设备。");
        if (!this.bluetooth?.requestDevice) throw new Error("请用电脑Chrome或Edge打开localhost/HTTPS页面，当前浏览器未提供Web Bluetooth。");
        // 不要求广播包携带FFE0，以兼容这块模块的广播格式。
        device = await this.bluetooth.requestDevice({
          filters: [{ name: "HC-05" }], optionalServices: [SERVICE]
        });
        assertCurrent();
        this.device = device;
      }
      device.addEventListener("gattserverdisconnected", this.disconnected);
      try {
        const server = await device.gatt.connect();
        assertCurrent();
        const service = await server.getPrimaryService(SERVICE);
        assertCurrent();
        const characteristic = await service.getCharacteristic(UART);
        assertCurrent();
        if (!characteristic.properties.write && !characteristic.properties.writeWithoutResponse) {
          throw new Error("FFE1不支持写入，当前设备规格与本次实测不同。");
        }
        if (!characteristic.properties.notify && !characteristic.properties.indicate) {
          throw new Error("FFE1不支持通知，无法接收UNO回执。");
        }
        this.characteristic = characteristic;
        this.buffer = "";
        this.decoder = new TextDecoder();
        characteristic.addEventListener("characteristicvaluechanged", this.receive);
        await characteristic.startNotifications();
        assertCurrent();
        this.ready = true;
      } catch (error) {
        // 旧异步任务不能清除用户后来建立的新连接。
        if (generation === this.generation) {
          this.clearSession(false);
          if (device.gatt.connected) device.gatt.disconnect();
        } else if (this.device !== device && device.gatt.connected) {
          // 用户在连接完成前取消，迟到的GATT连接也要关闭。
          device.gatt.disconnect();
        }
        throw error;
      }
    }

    send(command) {
      if (!/^[0-5?hH]\n?$/.test(command)) return Promise.reject(new Error("只允许发送0～5或帮助指令?。"));
      if (!this.connected) return Promise.reject(new Error("HC-05蓝牙已断开。"));
      const generation = this.generation;
      const characteristic = this.characteristic;
      const operation = this.writeQueue.catch(() => {}).then(async () => {
        // 掉线前排队的动作作废，不能在重连后突然执行。
        if (generation !== this.generation || !this.connected || characteristic !== this.characteristic) {
          throw new Error("HC-05蓝牙已断开，旧指令已取消。");
        }
        try {
          const bytes = new TextEncoder().encode(command);
          // 实物FFE1支持Write；GATT写入成功不等于UNO已经执行。
          if (characteristic.properties.write && characteristic.writeValueWithResponse) {
            await characteristic.writeValueWithResponse(bytes);
          } else if (characteristic.properties.writeWithoutResponse && characteristic.writeValueWithoutResponse) {
            await characteristic.writeValueWithoutResponse(bytes);
          } else {
            await characteristic.writeValue(bytes);
          }
          if (generation !== this.generation) throw new Error("写入时蓝牙断开，指令是否到达UNO未知。");
        } catch (error) {
          // 写入失败时不重发动作：它可能已经到达UNO，重发会重复充气。
          if (generation === this.generation) {
            const device = this.device;
            this.clearSession(true, error);
            if (device?.gatt.connected) device.gatt.disconnect();
          }
          throw error;
        }
      });
      this.writeQueue = operation;
      return operation;
    }

    clearSession(notify, error = null) {
      const wasReady = this.ready;
      ++this.generation;
      this.ready = false;
      this.characteristic?.removeEventListener("characteristicvaluechanged", this.receive);
      this.characteristic = null;
      this.buffer = "";
      // 新连接有自己的队列；旧队列通过generation检查退出。
      this.writeQueue = Promise.resolve();
      if (notify && wasReady) this.onDisconnect(error);
    }

    disconnect() {
      const device = this.device;
      device?.removeEventListener("gattserverdisconnected", this.disconnected);
      this.clearSession(false);
      this.device = null;
      this.connectionPromise = null;
      if (device?.gatt.connected) device.gatt.disconnect();
    }
  };
});
