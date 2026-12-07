# companion-core

Lightweight emotional companion agent core: mood inertia, configurable emotion clustering, dual-skin animated pixel whale, and Arduino UNO R3 pneumatic hardware linkage.

## 🌸 Release v0.5.0 · 统一 5 类标准情绪 + Arduino UNO R3 气动联动

以 Arduino UNO R3 固件（[arduino/pneumatic_companion/pneumatic_companion.ino](arduino/pneumatic_companion/pneumatic_companion.ino)）中的 **5 类情绪类别为全链路唯一标准**，模型输出回复后经情绪聚类与惯性防抖，同步驱动左上角动态像素大肥鱼与 Arduino 气动执行：

| Arduino 串口指令 (`9600 baud`) | 标准聚类 ID | 中文标签 | 像素大肥鱼动作 | Arduino 气动动作 |
| :---: | :---: | :---: | :---: | --- |
| `1` | `joy` | 开心喜悦 😄 | 喜悦雀跃 6 帧 | A → B → C 依次起伏 × 3 轮 |
| `2` | `warmth` | 温暖亲昵 🥰 | 温暖抱心 6 帧 | A → B → C 依次累积充气并保压 |
| `3` | `calm` | 平静温和 😌 | 平静漂浮 6 帧 | A → B → C 舒缓呼吸 × 2 轮 |
| `4` | `sadness` | 委屈低落 😔 | 低落雨滴 6 帧 | 仅 A 袋：长保持后接 4 次短促抽噎，重复 3 轮 |
| `5` | `anger` | 生气恼火 😤 | 傲娇炸毛 6 帧 | A+B+C 同步脉冲 × 3 轮 |
| `0` | *(安全急停)* | 急停放气 🛑 | — | 立即停泵并打开全部气阀放气 |

### 核心特性
- **浏览器零安装直连 Arduino（Web Serial API）**：在桌面 Chrome / Edge 打开在线页 https://perry1622.github.io/companion-core/ 或本地页面，点左上角大肥鱼或情绪胶囊打开右侧磨砂抽屉 → 点击 **「连接 UNO R3 (9600)」** 即可直接选择 COM 串口联动，内置 UNO 复位等待、实时串口日志回显与 **「急停放气 (0)」** 安全按钮。
- **BLE 蓝牙网页直连**：对于名称为 `HC-05`、提供 `FFE0/FFE1` GATT 串口服务的 BLE 兼容模块，点击 **「连接HC-05蓝牙」**，无需蓝牙 COM 口。传统经典蓝牙 HC-05 的 SPP 不适用此按钮。接线、回执和排查见 [蓝牙与气囊使用说明](docs/hc05-ble.md)。
- **可选 Python 后端串口桥接**：本地运行 `python3 run.py`（安装了 `pyserial` 时）同样支持 `/api/arduino/*` 串口连接与 AI 回复自动下发；未装 `pyserial` 时零报错降级。
- **双款像素大肥鱼形象**：默认 **经典大肥鱼**（P2 侧颜像素款）+ 可选 **圆润小肥鱼**（Q 版软萌款），均由 `gpt-image-2.6-sunburst` 原生透明通道生成。
- **跨平台零依赖**：支持 GitHub Pages 纯浏览器直连与 Python stdlib 零依赖本地运行（`./start.sh` / `start.bat` / `python3 run.py`）。

## 运行测试

```bash
python3 -m unittest discover -s tests -v
```

BLE JavaScript 测试（Node.js 18+，无需安装 npm 包）：

```bash
node --test tests/test_hc05*.cjs
```
