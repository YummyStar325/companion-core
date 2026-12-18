/*
 * Momo 小鲸鱼 · 五种情绪拟态版（与 Emotion5_UNO_Mimic 同步）
 * Arduino UNO R3：五个低电平触发继电器，控制一个气泵和四个电磁阀。
 * USB串口或HC-05蓝牙均可接收指令：输入1～5播放一次，输入0停泵并泄气。
 * USB串口9600波特率；HC-05接D10/D11，模块UART数据模式也须匹配BT_BAUD。
 * 蓝牙收到指令后回传ACK，开始播放回传START，整段结束回传DONE。
 * 1=喜悦，2=温暖，3=平淡（呼吸），4=悲伤，5=愤怒。
 * 三个气囊入口阀、公共排气阀都是常开阀：断电打开，通电关闭。
 *
 * 【经常修改的位置】下方“二、动作参数区”：充气、保持、放气、间隔、重复次数。
 * 所有以_MS结尾的时间，单位都是毫秒：1000毫秒=1秒，200毫秒=0.2秒。
 * 例如，SAD_FILL_MS = 350 表示悲伤模式每轮开头给 A 充气 0.35 秒。
 * 修改后保存并重新上传到UNO，新的参数才会生效。
 *
 * 这是按时间控制的演示程序，尚未读取压力传感器，也没有气压阈值保护。
 * 延长充气时间不等于降低充气速度；实际鼓起程度需要结合气囊和气路实测。
 * 首次确认继电器与阀门动作时，先断开泵阀的12V负载电源。
 */
#include <Arduino.h>
#include <SoftwareSerial.h> // UNO使用软件串口接HC-05，USB串口仍可用于上传和调试。

// ==================== 一、接线与气囊编号 ====================
const uint8_t PUMP_PIN = 2;                    // D2 → 气泵继电器的IN口。
const uint8_t BRANCH_PINS[3] = {3, 4, 5};     // D3/D4/D5 → A/B/C入口阀继电器的IN口。
const uint8_t EXHAUST_PIN = 6;                // D6 → 公共排气阀继电器的IN口。
const uint8_t PRESSURE_OUT_PIN = 7;           // D7 → 压力模块OUT；本版暂不读取。
const uint8_t PRESSURE_SCK_PIN = 8;           // D8 → 压力模块SCK；本版固定输出低电平。
const bool BRANCH_NORMALLY_OPEN[3] = {true, true, true}; // A/B/C均为常开阀；true表示断电打开。
const bool EXHAUST_NORMALLY_OPEN = true;      // 公共排气阀也是常开阀。
const uint32_t SERIAL_BAUD = 9600;            // USB串口波特率；串口监视器要选同一个数值。
const uint8_t BT_RX_PIN = 10;                // UNO的接收脚D10 ← HC-05的TXD。
const uint8_t BT_TX_PIN = 11;                // UNO的发送脚D11 → 1k/2k分压 → HC-05的RXD，不能直接送5V信号。
const uint32_t BT_BAUD = 9600;               // 须与模块UART数据模式的波特率一致；兼容版以商家参数为准。
SoftwareSerial bluetooth(BT_RX_PIN, BT_TX_PIN); // 参数顺序是UNO接收脚、UNO发送脚。

// 下列编号表示“本步骤打开哪些气囊入口”；可用 | 把多个气囊组合起来。
const uint8_t NO_BAGS = 0x00;                 // 三个气囊入口全关，用于隔离保气。
const uint8_t BAG_A = 0x01;                   // 仅打开A入口（D3）。
const uint8_t BAG_B = 0x02;                   // 仅打开B入口（D4）。
const uint8_t BAG_C = 0x04;                   // 仅打开C入口（D5）。
const uint8_t ALL_BAGS = BAG_A | BAG_B | BAG_C; // 同时打开A、B、C入口。
// 组合例子：BAG_A | BAG_B 表示A+B；BAG_A | BAG_C 表示A+C。

// ==================== 二、动作参数区：主要修改这里 ====================
// A 在上、B 在中、C 在下。以下时间均为毫秒，放气计时结束并不保证气囊已经排空。
// 【通用时间】每次开泵前先切换阀门。整段开始和结束各排气一次，循环之间不插入整段排气。
const uint16_t VALVE_SETTLE_MS = 100;         // 选通气囊、关闭排气后，给阀门留出到位时间。
const uint16_t RESET_VENT_MS = 2000;          // 收到新模式后先一起放气，再开始第一轮。
const uint16_t END_VENT_MS = 2000;            // 最后一轮结束后一起放气，回传 DONE 后气路保持打开。

// 【1 喜悦】从下往上跃起，最上方再轻弹一下。每行依次写充气、保持、放气。
const uint8_t JOY_ROUNDS = 2;                 // C → B → A → A轻弹，整套重复两轮。
const uint16_t JOY_C_FILL_MS = 190, JOY_C_HOLD_MS = 70,  JOY_C_VENT_MS = 300;  // 下部 C 起跳。
const uint16_t JOY_B_FILL_MS = 210, JOY_B_HOLD_MS = 70,  JOY_B_VENT_MS = 300;  // 中部 B 接力。
const uint16_t JOY_A_FILL_MS = 240, JOY_A_HOLD_MS = 100, JOY_A_VENT_MS = 360;  // 上部 A 鼓起。
const uint16_t JOY_BOUNCE_GAP_MS = 180;       // A 第一次放气后，停顿多久再轻弹。
const uint16_t JOY_BOUNCE_FILL_MS = 150, JOY_BOUNCE_HOLD_MS = 50, JOY_BOUNCE_VENT_MS = 400; // A 轻弹。

// 【2 温暖】从中间向两端贴靠。B → A → C 依次累积，两端先松开，B 最后松开。
const uint8_t WARM_ROUNDS = 2;                 // 一次拥抱算一轮，输入 2 后连续做两轮。
const uint16_t WARM_B_FILL_MS = 170;          // 中部 B 先充气。
const uint16_t WARM_B_HOLD_MS = 420;          // B 先贴住，再接 A。
const uint16_t WARM_A_FILL_MS = 150;          // 上部 A 充气，B 已隔离保气。
const uint16_t WARM_A_HOLD_MS = 200;          // A 保持，再接 C。
const uint16_t WARM_C_FILL_MS = 150;          // 下部 C 充气，A、B 已隔离保气。
const uint16_t WARM_C_HOLD_MS = 200;          // C 保持，随后三囊一起保气。
const uint16_t WARM_ALL_HOLD_MS = 2000;       // 三囊入口都关闭，保气 2 秒。
const uint16_t WARM_AC_VENT_MS = 850;         // 只放掉 A、C 的气，B 保持关闭。
const uint16_t WARM_B_LAST_HOLD_MS = 700;     // 两端放气结束后，B 继续贴住的时间。
const uint16_t WARM_B_VENT_MS = 850;          // 仅轮间使用，先让 B 单独回落再开始下一轮。

// 【3 平淡】A → B → C 依次呼吸。保留每囊的保持和回落，放气结束即切换。
const uint8_t CALM_ROUNDS = 2;                // A、B、C 各起伏一次算一轮。
const uint16_t CALM_FILL_MS = 180;            // 每囊充气。
const uint16_t CALM_HOLD_MS = 900;            // 每囊停泵保持。
const uint16_t CALM_VENT_MS = 1500;           // 每囊放气回落。
const uint16_t CALM_GAP_MS = 0;               // 回落后的额外停顿，0 表示直接换阀。

// 【4 悲伤】每轮 A 长保持一次，然后 A → B → C 各抽噎一次。
const uint8_t SAD_ROUNDS = 3;                 // 沿用三轮。每轮有一次长动作和三次短动作。
const uint16_t SAD_ROUND_VENT_MS = 800;       // 第一、二轮结束后，三囊一起排气，再开始下一轮。
const uint16_t SAD_FILL_MS = 350;             // 开头只给 A 充气。
const uint16_t SAD_HOLD_MS = 1500;            // 停泵并关闭 A 入口，隔离保气 1.5 秒。
const uint16_t SAD_VENT_MS = 500;             // A 长保持结束后单独放气。
const uint16_t SAD_GAP_MS = 100;              // 沿用原版，长动作放气后停顿，再做 A、B、C 三次短动作。
const uint16_t SAD_SOB_FILL_MS = 250;         // 短动作每囊充气，充完立即放气。
const uint16_t SAD_SOB_VENT_MS = 150;         // 每次短抽噎后，当前气囊单独放气的时间。

// 【5 愤怒】A+B+C同时充气→保持→同时放气；按指定次数重复。
const uint8_t ANGER_BAGS = ALL_BAGS;          // 同时动作的组合；也可写BAG_A | BAG_C等。
const uint8_t ANGER_ROUNDS = 4;               // 重复4次。
const uint16_t ANGER_FILL_MS = 300;           // 每次同时给选中的气囊充气300毫秒。
const uint16_t ANGER_HOLD_MS = 180;           // 每次充完保持180毫秒。
const uint16_t ANGER_VENT_MS = 450;           // 每次一起放气450毫秒，再进入下一次。

// 【软件超时限制】不是气压保护；通常先保留这两个数值。
const uint16_t MAX_PUMP_ON_MS = 500;          // 连续开泵达到500毫秒就强制停止；各充气时长应小于此值。
const uint32_t MAX_RUN_MS = 30000UL;          // 整段模式达到30000毫秒（30秒）就停止并泄气。
// 增加重复次数/保持时长时，也要考虑整段是否超过30秒及下方MAX_STEPS的容量。

// ==================== 三、动作步骤与运行状态 ====================
// 以下通常不用修改。一个Step代表“用指定的气路状态保持若干毫秒”。

struct Step {
  uint16_t ms;             // 本步骤持续时间，单位毫秒。
  uint8_t openBags;        // 本步骤打开的气囊入口：A=1、B=2、C=4，组合时相加或使用 |。
  bool pump;               // true=开泵，false=停泵。
  bool exhaustOpen;        // true=打开公共排气，false=关闭公共排气。
};
const uint8_t MAX_STEPS = 60; // 最多存60步；重复次数过多导致超出时，会拒绝运行该模式。
Step steps[MAX_STEPS];       // 存放当前模式的全部步骤。
uint8_t stepCount = 0;       // 当前模式一共有多少步。
uint8_t stepIndex = 0;       // 当前正在执行第几步（从0开始）。
bool playing = false;       // 是否正在播放情绪动作。
bool resetting = false;     // 是否正在执行开始前的全部泄气。
bool pumpOn = false;        // 记录气泵当前是否开启。
uint8_t pendingMode = 0;    // 泄气后准备执行的模式；0表示只停止。
uint32_t stepStarted = 0;   // 本步骤开始的时间。
uint32_t resetStarted = 0;  // 开始前泄气的起始时间。
uint32_t runStarted = 0;    // 整段情绪动作的起始时间。
uint32_t pumpStarted = 0;   // 本次连续开泵的起始时间。
bool bluetoothHelpPending = false; // 蓝牙请求帮助时，等停泵阶段再发送较长文字。

// ==================== 四、底层开关控制 ====================
void relayPower(uint8_t pin, bool energized) {
  digitalWrite(pin, energized ? LOW : HIGH); // 低电平继电器：LOW吸合供电，HIGH断开。
}

void setPump(bool on) {
  if (on && !pumpOn) pumpStarted = millis(); // 从停泵变为开泵时，开始计连续运行时间。
  relayPower(PUMP_PIN, on);                 // 气泵继电器吸合时，气泵得到负载电源。
  pumpOn = on;                             // 更新气泵状态记录。
}

void setBranch(uint8_t i, bool open) {
  // i=0/1/2对应A/B/C。常开阀需要“通电关闭、断电打开”，所以这里自动反转。
  const bool energize = BRANCH_NORMALLY_OPEN[i] ? !open : open;
  relayPower(BRANCH_PINS[i], energize);
}

void setExhaust(bool open) {
  // 与入口阀同理：open=true表示实际气路打开，而不是继电器吸合。
  const bool energize = EXHAUST_NORMALLY_OPEN ? !open : open;
  relayPower(EXHAUST_PIN, energize);
}

void ventAll() {
  setPump(false); // 先停泵，再开排气。
  setExhaust(true); // 打开公共排气阀。
  for (uint8_t i = 0; i < 3; ++i) setBranch(i, true); // 三个入口一起打开，使三囊都可泄气。
}

// 往步骤表里添加一步。调用顺序：时间、打开哪些气囊、是否开泵、是否打开排气。
// 例：addStep(1500, BAG_A, false, true) = 仅A接通排气，停泵，等待1.5秒。
bool addStep(uint16_t ms, uint8_t bags, bool pump, bool exhaust) {
  if (ms == 0) return !pump; // 跳过零时长的保持或间隔，避免短暂切换阀门。开泵时长必须大于 0。
  if (stepCount >= MAX_STEPS || bags > ALL_BAGS ||
      (pump && (bags == 0 || exhaust || ms >= MAX_PUMP_ON_MS))) {
    return false; // 容量不足、气路参数错误或充气超出限制时，不添加步骤。
  }
  steps[stepCount++] = {ms, bags, pump, exhaust};
  return true;
}

// 添加“切换阀门→充气→停泵保持”三步。参数：气囊组合、充气毫秒数、保持毫秒数。
bool fillBag(uint8_t bags, uint16_t fillMs, uint16_t holdMs) {
  // 保持期间选中气囊的入口仍打开、公共排气关闭；泵侧需要止回阀防止倒流。
  return addStep(VALVE_SETTLE_MS, bags, false, false) && // 先关排气并选通气囊，等待阀门到位。
         addStep(fillMs, bags, true, false) &&         // 开泵充气，持续fillMs毫秒。
         addStep(holdMs, bags, false, false);          // 停泵保气，持续holdMs毫秒。
}

// 完成一次起伏，依次切阀、充气、保持、放气。保持为 0 时，停泵后直接放气。
bool pulseBag(uint8_t bags, uint16_t fillMs, uint16_t holdMs, uint16_t ventMs) {
  return fillBag(bags, fillMs, holdMs) && addStep(ventMs, bags, false, true);
}

// ==================== 五、五种情绪的动作组合 ====================
// 时间都引用上方参数区。只有想改动作顺序时，才需要修改这里。
// ok &= 的意思是记录步骤是否添加成功；只要有一步失败，整个模式就不会启动。
bool buildMode(uint8_t mode) {
  stepCount = 0; // 清空上一种模式的步骤数量。
  bool ok = true;
  switch (mode) {
    case 1: // 喜悦，最后一次轻弹放气后直接接下一轮的 C。
      for (uint8_t round = 0; round < JOY_ROUNDS; ++round) {
        ok &= pulseBag(BAG_C, JOY_C_FILL_MS, JOY_C_HOLD_MS, JOY_C_VENT_MS);
        ok &= pulseBag(BAG_B, JOY_B_FILL_MS, JOY_B_HOLD_MS, JOY_B_VENT_MS);
        ok &= pulseBag(BAG_A, JOY_A_FILL_MS, JOY_A_HOLD_MS, JOY_A_VENT_MS);
        ok &= addStep(JOY_BOUNCE_GAP_MS, NO_BAGS, false, true);
        ok &= pulseBag(BAG_A, JOY_BOUNCE_FILL_MS, JOY_BOUNCE_HOLD_MS, JOY_BOUNCE_VENT_MS);
      }
      break;
    case 2: // 温暖，每轮 B 先贴住，A、C 跟上，两端先松开，B 最后松开。
      for (uint8_t round = 0; round < WARM_ROUNDS; ++round) {
        ok &= fillBag(BAG_B, WARM_B_FILL_MS, WARM_B_HOLD_MS);
        ok &= fillBag(BAG_A, WARM_A_FILL_MS, WARM_A_HOLD_MS);
        ok &= fillBag(BAG_C, WARM_C_FILL_MS, WARM_C_HOLD_MS);
        ok &= addStep(WARM_ALL_HOLD_MS, NO_BAGS, false, false);    // 三囊隔离保气。
        ok &= addStep(WARM_AC_VENT_MS, BAG_A | BAG_C, false, true); // 只让两端接通排气，B 继续保气。
        ok &= addStep(WARM_B_LAST_HOLD_MS, NO_BAGS, false, true);  // 两端放气结束，B 继续保持。
        if (round + 1 < WARM_ROUNDS) {
          ok &= addStep(WARM_B_VENT_MS, BAG_B, false, true); // 轮间只放 B，最后一轮直接进入统一排气。
        }
      }
      break;
    case 3: // 平淡，每囊完成一次呼吸再切到下一囊。
      for (uint8_t round = 0; round < CALM_ROUNDS; ++round) {
        for (uint8_t bag = 0; bag < 3; ++bag) {
          ok &= pulseBag(1U << bag, CALM_FILL_MS, CALM_HOLD_MS, CALM_VENT_MS);
          ok &= addStep(CALM_GAP_MS, NO_BAGS, false, true);
        }
      }
      break;
    case 4: // 悲伤，A 长保持后，A、B、C 依次短促起伏。共用排气阀，充放气不重叠。
      for (uint8_t round = 0; round < SAD_ROUNDS; ++round) {
        // 本轮的长动作单独关阀保气。长、短动作开泵前都先等 VALVE_SETTLE_MS。
        ok &= fillBag(BAG_A, SAD_FILL_MS, 0);             // 切阀并给 A 充气，跳过默认的开阀保持。
        ok &= addStep(SAD_HOLD_MS, NO_BAGS, false, false); // 停泵，关三囊入口和排气阀，让 A 保气。
        ok &= addStep(SAD_VENT_MS, BAG_A, false, true);    // 重新打开 A 入口和公共排气阀。
        ok &= addStep(SAD_GAP_MS, NO_BAGS, false, true); // 长动作与第一次抽噎之间的停顿。
        for (uint8_t bag = 0; bag < 3; ++bag) {
          // 0 表示充完立即放气。当前囊的放气计时结束后，才切换下一囊。
          ok &= pulseBag(1U << bag, SAD_SOB_FILL_MS, 0, SAD_SOB_VENT_MS);
        }
        if (round + 1 < SAD_ROUNDS) {
          ok &= addStep(SAD_ROUND_VENT_MS, ALL_BAGS, false, true); // 轮间三囊同排，最后一轮使用统一结束排气。
        }
      }
      break;
    case 5: // 愤怒，沿用原版三囊同步起伏的节奏。
      for (uint8_t round = 0; round < ANGER_ROUNDS; ++round) {
        ok &= pulseBag(ANGER_BAGS, ANGER_FILL_MS, ANGER_HOLD_MS, ANGER_VENT_MS);
      }
      break;
    default:
      return false; // 不接受1～5以外的模式编号。
  }
  ok &= addStep(END_VENT_MS, ALL_BAGS, false, true); // 五种模式动作结束后，统一全部泄气。
  return ok;
}

// ==================== 六、执行步骤与接收串口命令 ====================
void startStep() {
  const Step &s = steps[stepIndex]; // 取出当前步骤。
  if (!s.pump) setPump(false); // 非充气步骤，先停泵，再切换阀门。
  setExhaust(s.exhaustOpen);   // 设置公共排气阀。
  // 换囊时先发出关闭旧入口的指令，再打开新入口（包括 C 切回 A）。
  for (uint8_t i = 0; i < 3; ++i) if (!(s.openBags & (1U << i))) setBranch(i, false);
  for (uint8_t i = 0; i < 3; ++i) if (s.openBags & (1U << i)) setBranch(i, true);
  if (s.pump) setPump(true);   // 充气前已有等待阀门到位的步骤，这里正式开泵。
  stepStarted = millis();     // 记录本步骤开始时间。
}

void beginReset(uint8_t mode) {
  playing = false;            // 取消正在播放的旧模式。
  pendingMode = mode;         // 记住待执行的新模式；0表示只停止。
  ventAll();                 // 立即停泵并全部泄气。
  resetting = true;           // 进入开始前的泄气等待阶段。
  resetStarted = millis();   // 开始计时RESET_VENT_MS。
  Serial.print(F("VENT / pending mode: "));
  Serial.println(mode);
  // 回执在停泵后发送，避免软件串口发送占用充气步骤的时间。
  // ACK只表示指令已收到；START才表示开始动作，DONE表示整段动作结束。
  bluetooth.print(F("ACK "));
  bluetooth.println(mode);
}

void showHelp() {
  // 串口提示沿用英文；对应中文含义见文件开头，动作参数见上方第二部分。
  Serial.println(F("1=JOY 2=WARMTH 3=CALM_BREATH 4=SADNESS 5=ANGER"));
  Serial.println(F("0=STOP+VENT; ?=HELP. USB 9600; BT on D10/D11."));
  Serial.println(F("Timed demo, NOT pressure controlled. BT baud: see BT_BAUD."));
}

// USB与蓝牙共用同一套数字指令；只发送0～5加可选换行，不要发送整段聊天文本/JSON。
void readCommands(Stream &input, int8_t &request, bool &stopRequested, bool fromBluetooth) {
  while (input.available()) {
    const char c = input.read();
    if (c == '0') stopRequested = true; // 两个通道中只要收到0，就优先取消动作。
    else if (c >= '1' && c <= '5') request = c - '0';
    else if (c == '?' || c == 'h' || c == 'H') {
      if (fromBluetooth) bluetoothHelpPending = true;
      else showHelp();
    }
    // 忽略回车、换行和其他字符；网页发送"4\n"也可识别。
  }
}

void setup() {
  // 上电只执行一次。先写HIGH再设输出，减少低电平继电器初始化时误吸合。
  // 这不能保证复位/启动期间引脚处于高阻态时的实际电平。
  for (uint8_t pin = 2; pin <= 6; ++pin) {
    digitalWrite(pin, HIGH); // HIGH=继电器不吸合。
    pinMode(pin, OUTPUT);    // D2～D6设为输出口。
  }
  // 压力模块芯片协议尚未确认，本版只固定时钟脚，不读取或计算压力。
  digitalWrite(PRESSURE_SCK_PIN, LOW);
  pinMode(PRESSURE_SCK_PIN, OUTPUT);
  pinMode(PRESSURE_OUT_PIN, INPUT);
  Serial.begin(SERIAL_BAUD); // 打开USB串口。
  bluetooth.begin(BT_BAUD);  // 打开HC-05的UART串口，随后同时监听USB和蓝牙。
  ventAll();                // 默认停泵、全部泄气，不自动播放情绪。
  showHelp();               // 打印可输入的命令。
  bluetooth.println(F("READY")); // 若蓝牙此时尚未连接，电脑可能收不到；连接后可发送?查询帮助。
}

void loop() {
  // 持续循环，不使用delay()阻塞等待，因此动作中也能读取新的串口命令。
  // 同一轮读取USB和蓝牙：只要有0就优先停止，否则采用最后读到的1～5。
  int8_t request = -1;       // -1表示这一轮还没收到新的模式。
  bool stopRequested = false;
  readCommands(Serial, request, stopRequested, false);    // 先读USB串口。
  readCommands(bluetooth, request, stopRequested, true);  // 再读D10/D11的蓝牙串口。
  if (stopRequested) beginReset(0);
  else if (request >= 1) beginReset(request);

  const uint32_t now = millis(); // UNO自启动以来的毫秒数，用来判断动作时间是否到达。
  // 连续开泵时间过长：马上停泵并泄气。
  if (pumpOn && (uint32_t)(now - pumpStarted) >= MAX_PUMP_ON_MS) {
    beginReset(0);
    Serial.println(F("FAULT: continuous pump timeout; stopped and venting."));
    bluetooth.println(F("FAULT pump_timeout"));
    return;
  }
  // 整段播放时间过长：同样停止；防止修改参数后整段长时间运行。
  if (playing && (uint32_t)(now - runStarted) >= MAX_RUN_MS) {
    beginReset(0);
    Serial.println(F("FAULT: sequence timeout; stopped and venting."));
    bluetooth.println(F("FAULT sequence_timeout"));
    return;
  }
  if (bluetoothHelpPending && !pumpOn) { // 软件串口发文字时会占用时间，帮助信息只在停泵阶段发送。
    bluetoothHelpPending = false;
    bluetooth.println(F("0=STOP;1=JOY;2=WARMTH;3=CALM;4=SADNESS;5=ANGER"));
  }
  if (resetting) { // 等待开始前的全部泄气完成。
    if ((uint32_t)(now - resetStarted) < RESET_VENT_MS) return;
    resetting = false;
    if (!pendingMode) { // 输入的是0，只停止，不播放新模式。
      Serial.println(F("STOPPED: pump off; all air paths open."));
      bluetooth.println(F("STOPPED"));
      return;
    }
    const uint8_t mode = pendingMode;
    pendingMode = 0;
    if (!buildMode(mode)) { // 生成步骤；参数不合规或步骤太多时，放弃执行。
      ventAll();
      Serial.println(F("FAULT: invalid sequence."));
      bluetooth.println(F("FAULT invalid_sequence"));
      return;
    }
    Serial.print(F("START mode "));
    Serial.println(mode);
    bluetooth.print(F("START ")); // 尚未开泵，在这里回传本次开始执行的模式。
    bluetooth.println(mode);
    if (!stepCount) { // 若没有可执行步骤，保持停泵和全部泄气。
      ventAll();
      Serial.println(F("IDLE: no steps; pump off and venting."));
      bluetooth.println(F("IDLE"));
      return;
    }
    stepIndex = 0; // 从第一步开始。
    runStarted = millis();
    playing = true;
    startStep();
    return;
  }
  if (playing && (uint32_t)(now - stepStarted) >= steps[stepIndex].ms) { // 当前步骤到时。
    if (++stepIndex < stepCount) startStep(); // 还有下一步，就执行下一步。
    else {
      playing = false;
      ventAll(); // 全部步骤结束：停泵，所有气路保持打开泄气。
      Serial.println(F("DONE: pump off; all air paths open."));
      bluetooth.println(F("DONE")); // 电脑网页现有串口日志会显示这条回传。
    }
  }
}
